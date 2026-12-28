/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* download.c -- networking and hashes.
 *
 * See download.h for the boundary this file keeps: ONLY what has to touch
 * Windows lives here (WinHTTP for networking, BCrypt for hashing,
 * GetDiskFreeSpaceExA for free space). Every decision about what is missing,
 * which manifest entry to pick, and how much space is needed stays in
 * variants.c, tested without a network: mixing it in here would break that
 * boundary.
 *
 * SAME PRINCIPLE AS data.c, not log.c: errors are reported via the return
 * value and caller-provided error string, never logged somewhere -- this
 * module does not know log.c.
 *
 * WHY WCHAR_T IN HERE, when the rest of the shell uses ...A APIs (see
 * file_nome_trasportabile in shell.h): WinHTTP has no ANSI variants.
 * WinHttpOpenRequest, WinHttpConnect, and WinHttpCrackUrl are wide-string
 * ONLY. Conversion (via ampia() below) stays confined to what touches WinHTTP
 * -- host, verb, headers, request path -- while disk paths (destination, its
 * ".parziale", the free-space folder) stay narrow strings as everywhere else
 * in the shell, since fopen and Win32 *A APIs accept them directly.
 *
 * THREE THINGS THAT LOOK LIKE DETAILS:
 *
 * 1) CROSS-HOST REDIRECTS. SourceForge URLs end in /download and redirect to a
 *    mirror on a different host from the initial request. WinHttpSetOption
 *    with WINHTTP_OPTION_REDIRECT_POLICY = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS
 *    makes that EXPLICIT instead of relying on defaults: without it, a Windows
 *    policy change on a future machine would download the redirect page
 *    instead of the image, showing up as a file starting with '<' (HTML)
 *    instead of 'P' 'K' (zip) -- caught only by the sha256 mismatch long
 *    after spending bandwidth.
 *
 * 2) RESUME THAT CAN FAIL IN A SPECIFIC WAY. A 1.17 GB download on a home link
 *    drops, so we resume with "Range: bytes=<gia>-" appending to ".parziale".
 *    But the server may IGNORE that header and reply 200 with the full image
 *    instead of 206 with the remainder: continuing to append would double the
 *    file. Here we detect that from the status code and restart (truncating
 *    ".parziale") instead of assuming 200 and 206 are equivalent.
 *
 * 3) RENAME ONLY AFTER HASH, DELETE IF WRONG. The file always downloads to
 *    "<destinazione>.parziale" and moves to the real name only after the
 *    sha256 (computed in chunks with BCrypt, never loading all 1.17 GB into
 *    memory) matches the expected one. If it does not match, the partial file
 *    is deleted and reported: a corrupt mirror must not leave a file that
 *    looks resumable on the next attempt instead of needing a restart. */
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

#include "download.h"

/* --- narrow -> wide conversion, confined to what touches WinHTTP ------- */

/* Converts s (this machine's ANSI codepage, as everywhere in the shell) into
 * dest holding up to max wchar_t including the terminator. false if s does
 * not fit: callers treat such a request as "URL too long", not a different
 * silently truncated URL. */
static bool ampia(const char *s, wchar_t *dest, int max)
{
    return MultiByteToWideChar(CP_ACP, 0, s, -1, dest, max) > 0;
}

/* --- one HTTP GET request, with or without resume ---------------------- */

typedef struct {
    HINTERNET sessione;
    HINTERNET connessione;
    HINTERNET richiesta;
} ScRichiesta;

static void sc_chiudi_richiesta(ScRichiesta *r)
{
    if (r->richiesta) {
        WinHttpCloseHandle(r->richiesta);
    }
    if (r->connessione) {
        WinHttpCloseHandle(r->connessione);
    }
    if (r->sessione) {
        WinHttpCloseHandle(r->sessione);
    }
    memset(r, 0, sizeof(*r));
}

/* Reads a numeric header (here only Content-Length) as digits only and
 * parses it by hand: WinHttpQueryHeaders with WINHTTP_QUERY_FLAG_NUMBER puts
 * it in a DWORD, which saturates at 4 GB -- a bogus limit for a project that
 * already downloads images near that threshold. false if missing or not all
 * digits. */
static bool sc_content_length(HINTERNET richiesta, uint64_t *fuori)
{
    wchar_t buf[32];
    DWORD buf_n = sizeof(buf);
    size_t i, n;

    if (!WinHttpQueryHeaders(richiesta, WINHTTP_QUERY_CONTENT_LENGTH,
                             WINHTTP_HEADER_NAME_BY_INDEX, buf, &buf_n,
                             WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }
    n = wcslen(buf);
    if (n == 0 || n >= 20) {
        return false;
    }
    *fuori = 0;
    for (i = 0; i < n; i++) {
        if (buf[i] < L'0' || buf[i] > L'9') {
            return false;
        }
        *fuori = (*fuori * 10) + (uint64_t)(buf[i] - L'0');
    }
    return true;
}

/* Opens a GET to url and leaves the response ready to read: *status gets the
 * HTTP code, and if lunghezza is non-NULL, *lunghezza and *lunghezza_nota give
 * the declared Content-Length (false if the server omits it).
 *
 * range_da >= 0 adds "Range: bytes=<range_da>-": resume mode. -1 means no
 * Range header: fresh download, also used by scarica_testo, which never
 * resumes text mid-stream.
 *
 * WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS is ALWAYS set, even when the caller
 * does not expect a redirect: see point 1 in the file header comment.
 *
 * On success, the caller reads the body from r->richiesta using
 * WinHttpQueryDataAvailable / WinHttpReadData, and ALWAYS closes with
 * sc_chiudi_richiesta on success or failure. */
static bool sc_apri_richiesta(const char *url, int64_t range_da,
                              ScRichiesta *r, DWORD *status,
                              uint64_t *lunghezza, bool *lunghezza_nota,
                              char *errore, size_t errore_n)
{
    wchar_t url_l[2048];
    wchar_t schema[16];
    wchar_t host[256];
    wchar_t percorso[1024];
    wchar_t extra[1024];
    wchar_t oggetto[2048];
    URL_COMPONENTS uc;
    bool sicuro;
    DWORD politica = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    DWORD codice_n;

    memset(r, 0, sizeof(*r));
    if (lunghezza) {
        *lunghezza = 0;
    }
    if (lunghezza_nota) {
        *lunghezza_nota = false;
    }

    if (!ampia(url, url_l, (int)(sizeof(url_l) / sizeof(wchar_t)))) {
        snprintf(errore, errore_n, "URL too long or not convertible: %s",
                url);
        return false;
    }

    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszScheme = schema;
    uc.dwSchemeLength = (DWORD)(sizeof(schema) / sizeof(wchar_t));
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)(sizeof(host) / sizeof(wchar_t));
    uc.lpszUrlPath = percorso;
    uc.dwUrlPathLength = (DWORD)(sizeof(percorso) / sizeof(wchar_t));
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = (DWORD)(sizeof(extra) / sizeof(wchar_t));

    if (!WinHttpCrackUrl(url_l, 0, 0, &uc)) {
        snprintf(errore, errore_n, "malformed URL: %s", url);
        return false;
    }
    sicuro = (uc.nScheme == INTERNET_SCHEME_HTTPS);

    if (wcslen(percorso) + wcslen(extra) >=
        sizeof(oggetto) / sizeof(wchar_t)) {
        snprintf(errore, errore_n,
                "the request path is too long for %s", url);
        return false;
    }
    wcscpy(oggetto, percorso);
    wcscat(oggetto, extra);

    r->sessione = WinHttpOpen(L"Habumi/1.0",
                              WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                              0);
    if (!r->sessione) {
        snprintf(errore, errore_n, "WinHttpOpen failed (%lu)",
                (unsigned long)GetLastError());
        return false;
    }

    /* ALL FOUR TIMEOUTS, EXPLICIT AND NOT DEFAULTS, because one default is
     * UNLIMITED: WinHTTP resolves hostnames with no timeout (documented default
     * is 0, "waits forever"), and connect alone defaults to 60 s. With a
     * freshly dropped network -- unplugged cable, dead Wi-Fi, unreachable DNS
     * -- a thread stuck inside this function could never return.
     *
     * WHAT BREAKS WITHOUT THIS CALL, beyond a slow download: closing the shell
     * while downloading waits with a timeout (variante_ferma in main.c), and
     * that wait has a budget. With unlimited resolution there was no budget,
     * just a hope. From here it is arithmetic -- 5+10+30 s is the cap for
     * WinHttpSendRequest (resolve, connect, send; each starts only if the
     * previous succeeded), plus 30 s for WinHttpReceiveResponse, plus 30 s for
     * the in-flight read: 105 s, the number main.c sizes its exit wait on.
     *
     * The 30 s RECEIVE timeout is per operation, not for the whole download:
     * 64 KB failing to arrive in half a minute is a dead link, not a slow one,
     * and 1.17 GB keeps downloading as long as data flows.
     *
     * ON THE SESSION rather than the request: the connect timeout is needed
     * before a request exists. Failure is intentionally fatal -- continuing
     * would revert to unlimited resolution, the exact bug this call closes. */
    if (!WinHttpSetTimeouts(r->sessione, 5000, 10000, 30000, 30000)) {
        snprintf(errore, errore_n,
                "cannot set the network timeouts (%lu)",
                (unsigned long)GetLastError());
        sc_chiudi_richiesta(r);
        return false;
    }

    r->connessione = WinHttpConnect(r->sessione, host, uc.nPort, 0);
    if (!r->connessione) {
        snprintf(errore, errore_n, "connection to %s failed (%lu)", url,
                (unsigned long)GetLastError());
        sc_chiudi_richiesta(r);
        return false;
    }

    r->richiesta = WinHttpOpenRequest(r->connessione, L"GET", oggetto, NULL,
                                      WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      sicuro ? WINHTTP_FLAG_SECURE : 0);
    if (!r->richiesta) {
        snprintf(errore, errore_n, "request to %s not created (%lu)", url,
                (unsigned long)GetLastError());
        sc_chiudi_richiesta(r);
        return false;
    }

    /* See point 1 in the file header comment: explicit, not default, because
     * a SourceForge redirect switches hosts. Failure of WinHttpSetOption here
     * is not as fatal as the rest: at worst it falls back to Windows' default,
     * which already follows most redirects -- still, try unconditionally. */
    WinHttpSetOption(r->richiesta, WINHTTP_OPTION_REDIRECT_POLICY, &politica,
                     sizeof(politica));

    if (range_da >= 0) {
        char intest_s[64];
        wchar_t intest_l[64];

        if (snprintf(intest_s, sizeof(intest_s), "Range: bytes=%llu-",
                    (unsigned long long)range_da) >= (int)sizeof(intest_s)) {
            snprintf(errore, errore_n, "Range header too long");
            sc_chiudi_richiesta(r);
            return false;
        }
        if (!ampia(intest_s, intest_l,
                  (int)(sizeof(intest_l) / sizeof(wchar_t)))) {
            snprintf(errore, errore_n,
                    "Range header not convertible");
            sc_chiudi_richiesta(r);
            return false;
        }
        if (!WinHttpAddRequestHeaders(r->richiesta, intest_l,
                                      (DWORD)wcslen(intest_l),
                                      WINHTTP_ADDREQ_FLAG_ADD)) {
            snprintf(errore, errore_n,
                    "cannot add the Range header (%lu)",
                    (unsigned long)GetLastError());
            sc_chiudi_richiesta(r);
            return false;
        }
    }

    if (!WinHttpSendRequest(r->richiesta, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        snprintf(errore, errore_n, "request to %s not sent (%lu)",
                url, (unsigned long)GetLastError());
        sc_chiudi_richiesta(r);
        return false;
    }
    if (!WinHttpReceiveResponse(r->richiesta, NULL)) {
        snprintf(errore, errore_n, "no answer from %s (%lu)", url,
                (unsigned long)GetLastError());
        sc_chiudi_richiesta(r);
        return false;
    }

    codice_n = sizeof(*status);
    if (!WinHttpQueryHeaders(r->richiesta,
                             WINHTTP_QUERY_STATUS_CODE |
                                     WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, status, &codice_n,
                             WINHTTP_NO_HEADER_INDEX)) {
        snprintf(errore, errore_n, "status code missing from %s (%lu)", url,
                (unsigned long)GetLastError());
        sc_chiudi_richiesta(r);
        return false;
    }

    if (lunghezza) {
        uint64_t cl;
        bool nota = sc_content_length(r->richiesta, &cl);

        *lunghezza = nota ? cl : 0;
        if (lunghezza_nota) {
            *lunghezza_nota = nota;
        }
    }

    return true;
}

/* --- scarica_testo ----------------------------------------------------- */

bool scarica_testo(const char *url, char *fuori, size_t fuori_n,
                   char *errore, size_t errore_n)
{
    ScRichiesta r;
    DWORD status = 0;
    size_t usati = 0;

    errore[0] = '\0';
    if (fuori_n == 0) {
        snprintf(errore, errore_n, "empty output buffer");
        return false;
    }
    fuori[0] = '\0';
    if (url == NULL || url[0] == '\0') {
        snprintf(errore, errore_n, "empty URL");
        return false;
    }

    if (!sc_apri_richiesta(url, -1, &r, &status, NULL, NULL, errore,
                           errore_n)) {
        return false;
    }
    if (status != 200) {
        snprintf(errore, errore_n, "HTTP %lu from %s (expected 200)",
                (unsigned long)status, url);
        sc_chiudi_richiesta(&r);
        return false;
    }

    for (;;) {
        DWORD disponibili = 0;
        DWORD letti = 0;
        size_t capienza;

        if (!WinHttpQueryDataAvailable(r.richiesta, &disponibili)) {
            snprintf(errore, errore_n, "read from %s interrupted (%lu)", url,
                    (unsigned long)GetLastError());
            sc_chiudi_richiesta(&r);
            return false;
        }
        if (disponibili == 0) {
            break;
        }
        capienza = fuori_n - 1 - usati;
        if (capienza == 0) {
            snprintf(errore, errore_n,
                    "answer from %s larger than the %zu-byte buffer", url,
                    fuori_n);
            sc_chiudi_richiesta(&r);
            return false;
        }
        if ((size_t)disponibili > capienza) {
            disponibili = (DWORD)capienza;
        }
        if (!WinHttpReadData(r.richiesta, fuori + usati, disponibili,
                             &letti) ||
            letti == 0) {
            snprintf(errore, errore_n, "read from %s interrupted (%lu)", url,
                    (unsigned long)GetLastError());
            sc_chiudi_richiesta(&r);
            return false;
        }
        usati += letti;
    }
    fuori[usati] = '\0';
    sc_chiudi_richiesta(&r);
    return true;
}

/* --- scarica_spazio_libero ---------------------------------------------- */

bool scarica_spazio_libero(const char *cartella, uint64_t *byte)
{
    ULARGE_INTEGER liberi;

    if (cartella == NULL || byte == NULL) {
        return false;
    }
    if (!GetDiskFreeSpaceExA(cartella, &liberi, NULL, NULL)) {
        return false;
    }
    *byte = liberi.QuadPart;
    return true;
}

/* --- scarica_sha256_file ------------------------------------------------- */

bool scarica_sha256_file(const char *percorso, char *fuori65, char *errore,
                         size_t errore_n)
{
    static const char cifre[] = "0123456789abcdef";
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    NTSTATUS st;
    DWORD cb_oggetto = 0, cb_hash = 0, cb_scritti = 0;
    unsigned char oggetto_hash[1024];
    unsigned char digest[32];
    unsigned char blocco[65536];
    HANDLE file;
    DWORD letti;
    size_t i;
    bool ok = false;

    errore[0] = '\0';
    fuori65[0] = '\0';

    /* Read in chunks on purpose: this is 1.17 GB, and does not fit in memory
     * all at once -- nor should it, when all we need is streaming it once
     * through BCrypt. */
    /* Verification may overlap with QEMU startup. The handle must not be
     * inherited by the child, otherwise it blocks replacement. */
    file = CreateFileA(percorso, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        snprintf(errore, errore_n,
                "cannot open %s to hash it",
                percorso);
        return false;
    }

    st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (st != 0) {
        snprintf(errore, errore_n,
                "BCryptOpenAlgorithmProvider failed (0x%lx)",
                (unsigned long)st);
        CloseHandle(file);
        return false;
    }

    st = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&cb_oggetto,
                           sizeof(cb_oggetto), &cb_scritti, 0);
    if (st != 0 || cb_oggetto == 0 || cb_oggetto > sizeof(oggetto_hash)) {
        snprintf(errore, errore_n,
                "unexpected hash object size (%lu)",
                (unsigned long)cb_oggetto);
        goto fine;
    }

    st = BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&cb_hash,
                           sizeof(cb_hash), &cb_scritti, 0);
    if (st != 0 || cb_hash != sizeof(digest)) {
        snprintf(errore, errore_n, "unexpected hash length (%lu)",
                (unsigned long)cb_hash);
        goto fine;
    }

    st = BCryptCreateHash(alg, &hash, oggetto_hash, cb_oggetto, NULL, 0, 0);
    if (st != 0) {
        snprintf(errore, errore_n, "BCryptCreateHash failed (0x%lx)",
                (unsigned long)st);
        goto fine;
    }

    for (;;) {
        if (!ReadFile(file, blocco, sizeof(blocco), &letti, NULL)) {
            snprintf(errore, errore_n, "read of %s interrupted (%lu)",
                    percorso, (unsigned long)GetLastError());
            goto fine;
        }
        if (letti == 0) break;
        st = BCryptHashData(hash, blocco, letti, 0);
        if (st != 0) {
            snprintf(errore, errore_n, "BCryptHashData failed (0x%lx)",
                    (unsigned long)st);
            goto fine;
        }
    }

    st = BCryptFinishHash(hash, digest, sizeof(digest), 0);
    if (st != 0) {
        snprintf(errore, errore_n, "BCryptFinishHash failed (0x%lx)",
                (unsigned long)st);
        goto fine;
    }

    for (i = 0; i < sizeof(digest); i++) {
        fuori65[i * 2] = cifre[digest[i] >> 4];
        fuori65[i * 2 + 1] = cifre[digest[i] & 0x0F];
    }
    fuori65[sizeof(digest) * 2] = '\0';
    ok = true;

fine:
    if (hash) {
        BCryptDestroyHash(hash);
    }
    if (alg) {
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    CloseHandle(file);
    return ok;
}

/* --- scarica_file helpers, pure or nearly pure --------------------------- */

/* Compares two sha256 hashes case-insensitively. NOT shared with
 * sha256_uguale in variants.c: that file stays PURE (see variants.h header
 * comment) and this one already touches Win32, so there is no common header
 * to hold such a small function without coupling one to the other. */
static bool sc_sha_uguale(const char *a, const char *b)
{
    size_t i;

    for (i = 0; a[i] != '\0' && b[i] != '\0'; i++) {
        char ca = a[i], cb = b[i];

        if (ca >= 'A' && ca <= 'F') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'F') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return a[i] == b[i];
}

/* Folder containing percorso, with trailing slash, or "." if percorso has
 * none: that is where free space is checked. Same logic as dati_cartella_temp
 * in data.c (both separators, same reason: var_percorsi uses '/', the rest of
 * the shell '\'), not shared for the same reason as sc_sha_uguale above. */
static bool sc_cartella_di(const char *percorso, char *dest, size_t max)
{
    const char *sep_win = strrchr(percorso, '\\');
    const char *sep_unix = strrchr(percorso, '/');
    const char *sep = sep_win;
    size_t dir_len;

    if (sep_unix && (!sep || sep_unix > sep)) {
        sep = sep_unix;
    }
    if (!sep) {
        if (max < 2) {
            return false;
        }
        dest[0] = '.';
        dest[1] = '\0';
        return true;
    }
    dir_len = (size_t)(sep - percorso) + 1;
    if (dir_len >= max) {
        return false;
    }
    memcpy(dest, percorso, dir_len);
    dest[dir_len] = '\0';
    return true;
}

/* Size of percorso, 0 if missing (or unreadable: the caller treats both the
 * same way, "no partial file to resume"). */
static uint64_t sc_dimensione_file(const char *percorso)
{
    WIN32_FILE_ATTRIBUTE_DATA info;

    if (!GetFileAttributesExA(percorso, GetFileExInfoStandard, &info)) {
        return 0;
    }
    return ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
}

/* --- scarica_file -------------------------------------------------------- */

bool scarica_file(const char *url, const char *destinazione,
                  const char *sha256_atteso, uint64_t byte_attesi,
                  ScaricaAvanzamento avanti, void *dato, char *errore,
                  size_t errore_n)
{
    char parziale[MAX_PATH + 16];
    char cartella[MAX_PATH];
    char sha_calc[65];
    uint64_t gia;
    ScRichiesta r;
    DWORD status = 0;
    uint64_t content_length = 0;
    bool content_length_nota = false;
    bool modalita_riprendi;
    uint64_t atteso;

    errore[0] = '\0';
    if (url == NULL || url[0] == '\0' || destinazione == NULL ||
        destinazione[0] == '\0') {
        snprintf(errore, errore_n, "empty URL or destination");
        return false;
    }

    if (snprintf(parziale, sizeof(parziale), "%s.parziale", destinazione) >=
        (int)sizeof(parziale)) {
        snprintf(errore, errore_n, "the path of %s is too long",
                destinazione);
        return false;
    }

    /* Destination already exists and is already the right one: do not
     * re-download, verify the hash and return success. If it does not match
     * (or cannot be read), do not report an error here: proceed below as if
     * missing, and MoveFileExA with MOVEFILE_REPLACE_EXISTING will replace it
     * at the end. */
    if (GetFileAttributesA(destinazione) != INVALID_FILE_ATTRIBUTES) {
        if (scarica_sha256_file(destinazione, sha_calc, errore, errore_n) &&
            sc_sha_uguale(sha_calc, sha256_atteso)) {
            errore[0] = '\0';
            return true;
        }
        errore[0] = '\0';
    }

    gia = sc_dimensione_file(parziale);
    if (gia > byte_attesi) {
        /* Larger than expected: corrupt, not a valid partial to resume from.
         * Restart from zero instead of building a Range no server can meet. */
        DeleteFileA(parziale);
        gia = 0;
    }

    if (gia < byte_attesi) {
        uint64_t serve = byte_attesi - gia;
        uint64_t liberi = 0;

        /* Check free space BEFORE opening a connection, not halfway through a
         * 1.17 GB download. */
        if (!sc_cartella_di(destinazione, cartella, sizeof(cartella))) {
            snprintf(errore, errore_n, "path of %s too long",
                    destinazione);
            return false;
        }
        if (!scarica_spazio_libero(cartella, &liberi)) {
            snprintf(errore, errore_n,
                    "cannot read the free space on %s", cartella);
            return false;
        }
        if (liberi < serve) {
            snprintf(errore, errore_n,
                    "not enough space for %s: %llu bytes needed, "
                    "%llu of %s",
                    destinazione, (unsigned long long)serve,
                    (unsigned long long)liberi, cartella);
            return false;
        }

        if (!sc_apri_richiesta(url, gia > 0 ? (int64_t)gia : -1, &r, &status,
                               &content_length, &content_length_nota, errore,
                               errore_n)) {
            return false;
        }

        if (gia > 0 && status == 206) {
            /* Server honors Range: append the rest. */
            modalita_riprendi = true;
            atteso = byte_attesi - gia;
        } else if (status == 200) {
            /* Server sends the whole file (Range absent, or sent and IGNORED):
             * see point 2 in the file header comment. Truncate any partial
             * file instead of appending, or the file ends up twice as long. */
            modalita_riprendi = false;
            gia = 0;
            atteso = byte_attesi;
        } else {
            snprintf(errore, errore_n,
                    "HTTP %lu from %s (expected 200 or 206)",
                    (unsigned long)status, url);
            sc_chiudi_richiesta(&r);
            return false;
        }

        /* A mismatched Content-Length is an error to name BEFORE downloading
         * a gigabyte, not a bad sha256 discovered after spending the bandwidth.
         * Missing entirely -> same treatment: do not download blindly. */
        if (!content_length_nota) {
            snprintf(errore, errore_n,
                    "the server declares no Content-Length for %s: stopping "
                    "before downloading",
                    url);
            sc_chiudi_richiesta(&r);
            return false;
        }
        if (content_length != atteso) {
            snprintf(errore, errore_n,
                    "Content-Length %llu from %s does not match the %llu bytes "
                    "expected: stopping before downloading",
                    (unsigned long long)content_length, url,
                    (unsigned long long)atteso);
            sc_chiudi_richiesta(&r);
            return false;
        }

        {
            FILE *f = fopen(parziale, modalita_riprendi ? "ab" : "wb");
            uint64_t fatti = gia;
            unsigned char blocco[65536];
            const char *motivo = NULL;

            if (f == NULL) {
                snprintf(errore, errore_n, "cannot write to %s",
                        parziale);
                sc_chiudi_richiesta(&r);
                return false;
            }

            for (;;) {
                DWORD disponibili = 0;
                DWORD letti = 0;

                if (!WinHttpQueryDataAvailable(r.richiesta, &disponibili)) {
                    motivo = "read interrupted";
                    break;
                }
                if (disponibili == 0) {
                    break;
                }
                if (disponibili > sizeof(blocco)) {
                    disponibili = (DWORD)sizeof(blocco);
                }
                if (!WinHttpReadData(r.richiesta, blocco, disponibili,
                                     &letti) ||
                    letti == 0) {
                    motivo = "read interrupted";
                    break;
                }
                if (fwrite(blocco, 1, letti, f) != letti) {
                    motivo = "write failed";
                    break;
                }
                fatti += letti;
                if (avanti != NULL && !avanti(fatti, byte_attesi, dato)) {
                    motivo = "cancelled";
                    break;
                }
            }

            fclose(f);
            sc_chiudi_richiesta(&r);

            if (motivo != NULL) {
                /* Neither "read interrupted" nor "cancelled" deletes the
                 * partial file: both resume on the next run, the exact case
                 * resume exists for. A failed write (disk full mid-way,
                 * permissions) likewise leaves the partial intact. */
                snprintf(errore, errore_n, "%s while downloading %s (%lu)", motivo,
                        url, (unsigned long)GetLastError());
                return false;
            }
        }
    }

    /* Final verification: both after downloading and when gia was already at
     * byte_attesi (e.g., a previous failed rename) with no extra network. */
    if (!scarica_sha256_file(parziale, sha_calc, errore, errore_n)) {
        /* errore already filled by scarica_sha256_file; keep the partial,
         * because the hash may not be wrong -- it could be a transient read
         * failure. */
        return false;
    }
    if (!sc_sha_uguale(sha_calc, sha256_atteso)) {
        /* Hash does NOT match: delete it. A corrupt mirror must not leave junk
         * that looks resumable on the next run. */
        DeleteFileA(parziale);
        snprintf(errore, errore_n,
                "wrong hash for %s: expected %s, got %s -- "
                "partial file deleted",
                destinazione, sha256_atteso, sha_calc);
        return false;
    }

    if (!MoveFileExA(parziale, destinazione, MOVEFILE_REPLACE_EXISTING)) {
        snprintf(errore, errore_n,
                "downloaded and verified but I cannot rename %s onto %s "
                "(%lu)",
                parziale, destinazione, (unsigned long)GetLastError());
        return false;
    }
    return true;
}
