/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* variants.c -- which Android image boots, and what is missing to boot it.
 *
 * See variants.h for why this module exists and the boundary it enforces. Only
 * the how lives here.
 *
 * STANDARD LIBRARY ONLY, like clipboard-frame.c: that is why this file
 * compiles and is tested standalone in test-shell.sh (empty dependency line),
 * without a VM or emulator. The first #include of windows.h written here
 * disables that test.
 *
 * NO LOGGING, for the same reason as clipboard-frame.c: errors are reported
 * via the return value and the caller-provided error string, not a line
 * written somewhere -- calling the log from here would pull in a shell module
 * and break the purity this file exists to preserve. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "variants.h"

/* Table of the two fixed paths, taken from the task as-is.
 *
 * NAMES ARE INTENTIONALLY ASYMMETRIC -- vanilla has no suffix -- and stay that
 * way so existing documentation about today's paths remains valid. The startup
 * log line (task sv-3, outside this pure module) says which variant is active
 * and from which files: that compensates for the asymmetry. */
static const struct {
    const char *immagine;
    const char *dati;
} tabella[VAR_QUANTE] = {
    { "guest/images/android/system.img",       "guest/images/android/data.img"       },
    { "guest/images/android/system-gapps.img", "guest/images/android/data-gapps.img" }
};

const char *var_testo(VarNome v)
{
    /* Any value other than VAR_GAPPS falls back to "vanilla", including an
     * out-of-table VarNome: same principle as the rest of the shell (e.g.,
     * dpi_scala with DPI zero) of not splitting a near-impossible case into a
     * branch no test can really hit. */
    return v == VAR_GAPPS ? "gapps" : "vanilla";
}

bool var_da_testo(const char *s, VarNome *fuori)
{
    if (s == NULL || fuori == NULL) {
        return false;
    }
    /* Unknown text does NOT touch *fuori, just as ap_trama_estrai leaves *lung
     * and *usati untouched on outcomes other than 1: the caller must be able
     * to distinguish "unknown" from "vanilla" to apply the fallback itself, as
     * specified (see var_da_testo in variants.h) -- if this function already
     * wrote VAR_VANILLA, the caller would no longer know whether the file
     * actually said "vanilla" or fell back. */
    if (strcmp(s, "vanilla") == 0) {
        *fuori = VAR_VANILLA;
        return true;
    }
    if (strcmp(s, "gapps") == 0) {
        *fuori = VAR_GAPPS;
        return true;
    }
    return false;
}

size_t var_config_riscrivi(const char *testo, VarNome v,
                          char *fuori, size_t max)
{
    const char *p;
    size_t usati = 0;
    bool trovata = false;

    if (!testo || !fuori || max == 0) {
        return 0;
    }
    for (p = testo; *p; ) {
        const char *fine = strchr(p, '\n');
        size_t n = fine ? (size_t)(fine - p) + 1 : strlen(p);
        const char *q = p;
        const char *limite = p + n;
        size_t chiave = 0;

        while (q < limite && (*q == ' ' || *q == '\t')) {
            q++;
        }
        if ((size_t)(limite - q) >= 8 && !strncmp(q, "variante", 8)) {
            chiave = 8;
        } else if ((size_t)(limite - q) >= strlen(VAR_CONFIG_CHIAVE) &&
                   !strncmp(q, VAR_CONFIG_CHIAVE, strlen(VAR_CONFIG_CHIAVE))) {
            chiave = strlen(VAR_CONFIG_CHIAVE);
        }
        if (chiave) {
            q += chiave;
            while (q < limite && (*q == ' ' || *q == '\t')) {
                q++;
            }
            if (q == limite || *q != '=') {
                chiave = 0;
            }
        }
        if (chiave) {
            if (!trovata) {
                int scritti = snprintf(fuori + usati, max - usati,
                                       VAR_CONFIG_CHIAVE "=%s\n", var_testo(v));
                if (scritti < 0 || (size_t)scritti >= max - usati) {
                    return 0;
                }
                usati += (size_t)scritti;
                trovata = true;
            }
        } else {
            if (n >= max - usati) {
                return 0;
            }
            memcpy(fuori + usati, p, n);
            usati += n;
        }
        p += n;
    }
    if (!trovata) {
        int scritti;

        if (usati && fuori[usati - 1] != '\n') {
            if (max - usati <= 1) {
                return 0;
            }
            fuori[usati++] = '\n';
        }
        scritti = snprintf(fuori + usati, max - usati,
                           VAR_CONFIG_CHIAVE "=%s\n", var_testo(v));
        if (scritti < 0 || (size_t)scritti >= max - usati) {
            return 0;
        }
        usati += (size_t)scritti;
    }
    fuori[usati] = '\0';
    return usati;
}

void var_percorsi(VarNome v, const char **immagine, const char **dati)
{
    int i = (v == VAR_GAPPS) ? VAR_GAPPS : VAR_VANILLA;

    if (immagine != NULL) {
        *immagine = tabella[i].immagine;
    }
    if (dati != NULL) {
        *dati = tabella[i].dati;
    }
}

/* Copies the next word of *p (delimited by space or tab) into dest, advancing
 * *p past it. Returns false if the word does not fit in max chars (including
 * terminator) -- which here means "malformed line", not "silently truncated
 * field" -- or if there is no word at this point (EOL or whitespace only). */
static bool prossima_parola(const char **p, char *dest, size_t max)
{
    size_t n = 0;
    const char *s = *p;

    while (*s == ' ' || *s == '\t') {
        s++;
    }
    while (*s != '\0' && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') {
        if (n + 1 >= max) {
            return false;
        }
        dest[n] = *s;
        n++;
        s++;
    }
    dest[n] = '\0';
    *p = s;
    return n > 0;
}

/* True if only whitespace remains until end of line: detects a fifth field
 * that would otherwise be silently ignored instead of failing the line. */
static bool resto_vuoto(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return *p == '\0' || *p == '\r' || *p == '\n';
}

/* Parses a byte count field: decimal digits ONLY, non-empty, unsigned --
 * "-1" is not a smaller uint64_t, it is a format error. A count overflowing
 * unsigned long long (more than any disk on this machine will ever hold) is
 * treated as non-numeric: strtoull saturates and would not report it alone. */
static bool leggi_byte(const char *s, uint64_t *n)
{
    const char *p;
    char *resto;
    unsigned long long v;

    if (s == NULL || *s == '\0') {
        return false;
    }
    for (p = s; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
    }
    /* Clear errno here: strtoull does not clear it on success, and an ERANGE
     * left by a previous call (to this or any other function) would reject a
     * valid byte field. And it is this check, not *resto, that backs the
     * comment above: on an all-digit field exceeding unsigned long long,
     * strtoull saturates to ULLONG_MAX while still setting *resto to '\0' --
     * only errno shows the difference. */
    errno = 0;
    v = strtoull(s, &resto, 10);
    if (*resto != '\0' || errno == ERANGE) {
        return false;
    }
    *n = (uint64_t)v;
    return true;
}

bool var_stato_leggi(VarStato *s, const char *percorso,
                     char *errore, size_t errore_n, int *riga)
{
    FILE *f;
    char linea[512];
    int n = 0;

    memset(s, 0, sizeof(*s));
    errore[0] = '\0';
    *riga = 0;

    f = fopen(percorso, "rb");
    if (f == NULL) {
        /* Missing is NOT an error: it is the state of someone who has not
         * chosen anything yet. s is already zeroed by the memset above. */
        return true;
    }

    while (fgets(linea, sizeof(linea), f)) {
        const char *p = linea;
        char variante_s[32], file_s[VAR_NOME_MAX], sha_s[256], byte_s[64];
        VarNome v = VAR_VANILLA;
        uint64_t byte;
        VarVoce *voce;
        bool e_vendor;

        n++;

        /* Line longer than the buffer: do not parse a tail as a separate line,
         * or line numbers shift for the rest of the file. Peek the next byte
         * rather than checking feof(), which is not yet set after an fgets
         * that filled the buffer exactly. */
        if (strchr(linea, '\n') == NULL) {
            int prossimo = fgetc(f);

            if (prossimo != EOF) {
                ungetc(prossimo, f);
                snprintf(errore, errore_n,
                        "Line too long (more than %d characters)",
                        (int)sizeof(linea) - 1);
                goto male;
            }
        }

        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '#' || *p == '\r' || *p == '\n' || *p == '\0') {
            continue;
        }

        if (!prossima_parola(&p, variante_s, sizeof(variante_s)) ||
            !prossima_parola(&p, file_s, sizeof(file_s)) ||
            !prossima_parola(&p, sha_s, sizeof(sha_s)) ||
            !prossima_parola(&p, byte_s, sizeof(byte_s))) {
            snprintf(errore, errore_n,
                    "Malformed line: missing fields, or a field is too "
                    "long (expected: variant filename sha256 bytes)");
            goto male;
        }
        if (!resto_vuoto(p)) {
            snprintf(errore, errore_n, "Extra fields after the four expected fields");
            goto male;
        }

        /* "vendor" is not a VarNome: it is unique, shared by both variants, and
         * has no /data (see VarStato.vendor in variants.h), so recognize its
         * line BEFORE asking var_da_testo, which would reject it as "unknown
         * variant". */
        e_vendor = strcmp(variante_s, "vendor") == 0;
        if (!e_vendor && !var_da_testo(variante_s, &v)) {
            snprintf(errore, errore_n, "Unknown variant: %s", variante_s);
            goto male;
        }
        if (strlen(sha_s) != VAR_SHA256_CIFRE) {
            snprintf(errore, errore_n,
                    "sha256 has %d digits instead of %d", (int)strlen(sha_s),
                    VAR_SHA256_CIFRE);
            goto male;
        }
        if (!leggi_byte(byte_s, &byte)) {
            snprintf(errore, errore_n, "Non-numeric byte count: %s", byte_s);
            goto male;
        }

        /* file_s is bounded by prossima_parola to VAR_NOME_MAX - 1 chars and
         * sha_s to exactly VAR_SHA256_CIFRE (just checked above): the two
         * strcpy calls below cannot overflow VarVoce's fields. */
        voce = e_vendor ? &s->vendor : &s->voci[v];
        strcpy(voce->file, file_s);
        strcpy(voce->sha256, sha_s);
        voce->byte = byte;
        continue;

    male:
        fclose(f);
        memset(s, 0, sizeof(*s));
        *riga = n;
        return false;
    }

    fclose(f);
    return true;
}

bool var_stato_scrivi(const VarStato *s, const char *percorso,
                      char *errore, size_t errore_n)
{
    FILE *f;
    int i;

    errore[0] = '\0';

    /* "wb" and not "w": on Windows "w" would translate every \n to \r\n, and
     * the resulting file would no longer match what var_stato_leggi expects to
     * read byte for byte -- the same reason log.c and clipboard frames avoid
     * it. */
    f = fopen(percorso, "wb");
    if (f == NULL) {
        snprintf(errore, errore_n, "Cannot write %s", percorso);
        return false;
    }

    for (i = 0; i < VAR_QUANTE; i++) {
        const VarVoce *voce = &s->voci[i];

        if (voce->file[0] == '\0') {
            /* Never chosen: no line for this variant, not a blank-fields line
             * var_stato_leggi would then have to parse. */
            continue;
        }
        if (fprintf(f, "%s %s %s %llu\n", var_testo((VarNome)i), voce->file,
                    voce->sha256, (unsigned long long)voce->byte) < 0) {
            snprintf(errore, errore_n, "Write failed for %s", percorso);
            fclose(f);
            return false;
        }
    }

    /* Vendor, using the same "vendor" keyword read above: same rule as the two
     * variants, no line if never downloaded. */
    if (s->vendor.file[0] != '\0') {
        if (fprintf(f, "vendor %s %s %llu\n", s->vendor.file, s->vendor.sha256,
                    (unsigned long long)s->vendor.byte) < 0) {
            snprintf(errore, errore_n, "Write failed for %s", percorso);
            fclose(f);
            return false;
        }
    }

    if (fclose(f) != 0) {
        snprintf(errore, errore_n, "Close failed for %s", percorso);
        return false;
    }
    return true;
}

/* Lowercases a hex digit. Decimal digits and all other characters pass
 * through unchanged: only A-F matter here, the only place a sha256 hash can
 * differ in case. */
static char sha256_minuscola(char c)
{
    if (c >= 'A' && c <= 'F') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

/* Compares two sha256 hashes case-insensitively.
 *
 * Waydroid's manifest writes hashes in lowercase, but certutil -- the Windows
 * tool used to compute a hash by hand -- prints them in UPPERCASE by default.
 * A variants.txt written or edited manually from certutil output would have
 * uppercase digits, and a case-sensitive check would report
 * VAR_IMPRONTA_SBAGLIATA on the right image -- which here means "won't boot".
 *
 * Do NOT use stricmp/strcasecmp: they are not standard C11 and would break
 * this module's purity (see the file header comment). The only letters in a
 * sha256 hash are A-F/a-f, so normalizing those suffices. */
static bool sha256_uguale(const char *a, const char *b)
{
    size_t i;

    for (i = 0; a[i] != '\0' && b[i] != '\0'; i++) {
        if (sha256_minuscola(a[i]) != sha256_minuscola(b[i])) {
            return false;
        }
    }
    return a[i] == b[i];
}

VarMancante var_cosa_manca(const VarStato *s, VarNome v,
                           bool immagine_c_e, bool dati_ci_sono,
                           const char *sha_del_file)
{
    const VarVoce *voce = &s->voci[v];

    /* Never downloaded, or file is gone: regardless of state, including an
     * unchosen entry (voce->file[0] == 0), for which no expected hash exists
     * anyway. */
    if (!immagine_c_e) {
        return VAR_MANCA_IMMAGINE;
    }
    /* File exists but is not the expected one: DO NOT boot "and try anyway".
     * For an unchosen entry voce->sha256 is empty, and a real file never has
     * that hash: we still land here, which is the prudent behavior -- a file
     * appearing without going through this state is not one to trust. */
    if (sha_del_file == NULL || !sha256_uguale(sha_del_file, voce->sha256)) {
        return VAR_IMPRONTA_SBAGLIATA;
    }
    if (!dati_ci_sono) {
        return VAR_MANCA_DATI;
    }
    return VAR_PRONTA;
}

/* Searches for the ordinary C string `ago` (a literal, hence NUL-terminated)
 * inside [inizio, fine), never reading at or past fine. strstr cannot be used
 * here: it expects a NUL-terminated haystack, and the manifest is not -- that
 * is why var_manifesto_piu_recente takes n instead of trusting a terminator
 * that network input may lack or place wrongly. */
static const char *manifesto_trova(const char *inizio, const char *fine,
                                   const char *ago)
{
    size_t lung = strlen(ago);
    const char *p;

    if (lung == 0 || (size_t)(fine - inizio) < lung) {
        return NULL;
    }
    for (p = inizio; p + lung <= fine; p++) {
        if (memcmp(p, ago, lung) == 0) {
            return p;
        }
    }
    return NULL;
}

/* Advances p past whitespace -- space, tab, CR, LF -- allowed by JSON between
 * a field's colon and its value, never reading at or past fine.
 *
 * THE REAL MANIFEST writes "datetime": 1775188491 with a space after the
 * colon, not "datetime":1775188491 without a space as originally assumed when
 * this file was first written: manifesto_numero and manifesto_stringa stopped
 * right on that space -- neither a digit nor the expected opening quote -- and
 * the real manifest was always rejected with "entry has no datetime, or
 * datetime is not numeric".
 *
 * HOW IT SLIPPED PAST 83 GREEN TESTS: the test JSON was handwritten in compact
 * form with no space after colons -- a test built on the imagined format, not
 * what Waydroid's server actually sends. See prova_manifesto_spaziatura_vera in
 * test-variants.c, which uses an authentic manifest excerpt and would have
 * failed on this bug before the fix.
 *
 * Not a general JSON parser (see the comment above var_manifesto_piu_recente):
 * tolerates whitespace only at the exact point this module checks, between
 * key and value. */
static const char *manifesto_salta_spazi(const char *p, const char *fine)
{
    while (p < fine && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    return p;
}

/* Extracts the value of a string field "name":"value", where `campo` is the
 * key including colon but WITHOUT the opening quote (e.g., "\"filename\":"):
 * real text may have whitespace before that quote (see manifesto_salta_spazi),
 * so it is not part of the searched literal -- look for it at runtime after
 * skipping whitespace. The value ends at the next quote.
 *
 * Fails without ever reading past `fine` in four cases: the field is absent
 * in [inizio, fine); no opening quote follows the field (and optional
 * whitespace); the string does not close before `fine` (truncated entry); the
 * value does not fit in max bytes including terminator -- in which case we
 * refuse rather than truncate, because a truncated filename yields a
 * nonexistent URL. */
static bool manifesto_stringa(const char *inizio, const char *fine,
                              const char *campo, char *dest, size_t max)
{
    const char *p = manifesto_trova(inizio, fine, campo);
    const char *q;
    size_t len;

    if (p == NULL) {
        return false;
    }
    p += strlen(campo);
    p = manifesto_salta_spazi(p, fine);
    if (p >= fine || *p != '"') {
        return false;
    }
    p++;
    q = p;
    while (q < fine && *q != '"') {
        q++;
    }
    if (q >= fine) {
        return false;
    }
    len = (size_t)(q - p);
    if (len + 1 > max) {
        return false;
    }
    memcpy(dest, p, len);
    dest[len] = '\0';
    return true;
}

/* Extracts the value of a numeric field "name":123, where `campo` is the key
 * including colon (e.g., "\"size\":"). Whitespace sent by the real manifest
 * may sit between colon and first digit -- see manifesto_salta_spazi -- and is
 * skipped before reading digits. The value is the following run of unsigned
 * decimal digits, parsed with leggi_byte just like variants.txt byte counts:
 * same empty and overflow rejections. Non-numeric values (letters, minus sign)
 * yield zero digits and fail here before calling leggi_byte.
 *
 * Also check what FOLLOWS the digits, because stopping at the first non-digit
 * is not enough: "1e10" would yield "1" and "123.5" would yield "123", both
 * accepted as valid numbers (1 and 123) instead of rejected -- the exact
 * opposite of this module's rule of refusing rather than misreading. An
 * under-read size feeds the free-space check and starts a download that does
 * not fit. In valid JSON only whitespace, a comma, or the closing brace may
 * follow a number: anything else (letter, dot, sign) is a format error, not a
 * number to truncate to its good prefix. */
static bool manifesto_numero(const char *inizio, const char *fine,
                             const char *campo, uint64_t *fuori)
{
    const char *p = manifesto_trova(inizio, fine, campo);
    const char *q;
    char buf[32]; /* a uint64_t has at most 20 digits, plus terminator */
    size_t len;

    if (p == NULL) {
        return false;
    }
    p += strlen(campo);
    p = manifesto_salta_spazi(p, fine);
    q = p;
    while (q < fine && *q >= '0' && *q <= '9') {
        q++;
    }
    len = (size_t)(q - p);
    if (len == 0 || len >= sizeof(buf)) {
        return false;
    }
    /* If q stopped right at fine, the character after the digits is the
     * delimiter the caller used for this slice -- in every case in this file,
     * the object's closing brace -- which is one of the allowed separators:
     * accept without reading *fine, because functions here never read at or
     * past fine. Only when a char remains INSIDE the slice (q < fine) do we
     * inspect it: that catches "e" in "1e10" or "." in "123.5". */
    if (q < fine) {
        char dopo = *q;

        if (dopo != ' ' && dopo != '\t' && dopo != '\r' && dopo != '\n' &&
            dopo != ',' && dopo != '}') {
            return false;
        }
    }
    memcpy(buf, p, len);
    buf[len] = '\0';
    return leggi_byte(buf, fuori);
}

bool var_manifesto_piu_recente(const char *json, size_t n, VarVoce *fuori,
                               char *errore, size_t errore_n)
{
    const char *fine;
    const char *p;
    uint64_t miglior_datetime = 0;
    bool trovata = false;
    VarVoce migliore;

    if (fuori == NULL) {
        return false;
    }
    if (json == NULL && n > 0) {
        return false;
    }
    errore[0] = '\0';
    memset(&migliore, 0, sizeof(migliore));

    if (n == 0) {
        snprintf(errore, errore_n, "Empty manifest");
        return false;
    }
    fine = json + n;

    /* Scan for "datetime": -- it is THE ANCHOR this loop uses to find each
     * entry, not just "the first field" of the real manifest shape. An entry
     * WITHOUT that key has nothing to be found by: the loop does not see it at
     * all and SKIPS IT SILENTLY without failing the manifest -- unlike a
     * missing field inside an entry that was found. For each "datetime" found,
     * look for the closing brace INSIDE THE BUFFER: if missing, the entry is
     * truncated and the entire manifest is rejected right there without reading
     * past fine. Another missing or out-of-range field in a found entry
     * (filename, id, size) likewise fails the whole manifest, not just that
     * entry: same principle as var_stato_leggi on a malformed line, for the
     * same reason -- a half-read result is worse than no result. */
    p = json;
    while ((p = manifesto_trova(p, fine, "\"datetime\":")) != NULL) {
        const char *oggetto_fine;
        char nome_file[VAR_NOME_MAX];
        char id[VAR_SHA256_CIFRE + 2]; /* +2: a 65-digit id must fit fully in
                                         * the buffer so the length check below
                                         * catches it instead of confusing it
                                         * with "does not fit". */
        char url[VAR_URL_MAX];
        uint64_t datetime, byte;

        oggetto_fine = manifesto_trova(p, fine, "}");
        if (oggetto_fine == NULL) {
            snprintf(errore, errore_n,
                    "Truncated manifest: an entry does not close within the "
                    "received buffer");
            return false;
        }

        if (!manifesto_numero(p, oggetto_fine, "\"datetime\":", &datetime)) {
            snprintf(errore, errore_n,
                    "Entry has no datetime, or datetime is not numeric");
            return false;
        }
        if (!manifesto_stringa(p, oggetto_fine, "\"filename\":", nome_file,
                               sizeof(nome_file))) {
            snprintf(errore, errore_n,
                    "Entry has no filename, or filename has %d or more characters",
                    VAR_NOME_MAX);
            return false;
        }
        if (!manifesto_stringa(p, oggetto_fine, "\"id\":", id,
                               sizeof(id))) {
            snprintf(errore, errore_n, "Entry has no id, or id is too long");
            return false;
        }
        if (strlen(id) != VAR_SHA256_CIFRE) {
            snprintf(errore, errore_n, "id has %d digits instead of %d",
                    (int)strlen(id), VAR_SHA256_CIFRE);
            return false;
        }
        if (!manifesto_numero(p, oggetto_fine, "\"size\":", &byte)) {
            snprintf(errore, errore_n, "Entry has no size, or size is not numeric");
            return false;
        }
        /* "url": the field var_manifesto_piu_recente did not read before this
         * fix -- see VarVoce.url for why reading it instead of reconstructing
         * it is needed. Same rule as filename: if it does not fit in the
         * buffer, reject the entry instead of truncating. */
        if (!manifesto_stringa(p, oggetto_fine, "\"url\":", url,
                               sizeof(url))) {
            snprintf(errore, errore_n,
                    "Entry has no url, or url has %d or more characters",
                    VAR_URL_MAX);
            return false;
        }

        if (!trovata || datetime > miglior_datetime) {
            miglior_datetime = datetime;
            strcpy(migliore.file, nome_file);
            strcpy(migliore.sha256, id);
            migliore.byte = byte;
            migliore.datetime = datetime;
            strcpy(migliore.url, url);
            trovata = true;
        }

        p = oggetto_fine + 1;
    }

    if (!trovata) {
        snprintf(errore, errore_n, "No entries in the manifest");
        return false;
    }

    *fuori = migliore;
    return true;
}

uint64_t var_spazio_necessario(VarMancante m, uint64_t archivio_byte,
                               uint64_t estratto_byte, uint64_t dati_byte)
{
    switch (m) {
    case VAR_PRONTA:
        return 0;
    case VAR_MANCA_DATI:
        return dati_byte;
    case VAR_MANCA_IMMAGINE:
    case VAR_IMPRONTA_SBAGLIATA:
        /* A wrong hash is repaired like a missing image: re-download the
         * archive and extract. dati_byte is counted even if /data already
         * exists -- overestimating here is the only error that avoids stalling
         * an install mid-way for unexpected lack of space, and the opposite
         * (counting only archive+extracted) would need to know if /data
         * exists, info this PURE function does not receive: var_cosa_manca
         * already consumed it to reach its outcome and does not return it. */
        return archivio_byte + estratto_byte + dati_byte;
    default:
        return 0;
    }
}

bool var_vendor_build_avviso(uint64_t datetime, char *avviso, size_t avviso_n)
{
    if (datetime == VENDOR_BUILD_ATTESA) {
        return false;
    }
    snprintf(avviso, avviso_n,
            "Selected vendor build %llu differs from expected build %llu: "
            "the audio HAL in the initramfs may not match",
            (unsigned long long)datetime,
            (unsigned long long)VENDOR_BUILD_ATTESA);
    return true;
}
