/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* drop.c -- drag-and-drop orchestration.
 *
 * WHY ITS OWN MODULE: it is the only place that knows a drop can hold TWO
 * actions. apk.c knows how to install, file.c knows how to copy, and neither
 * knows about the other; window.c receives the message and shows the dialog,
 * and knows nothing about adb. What holds them together lives here:
 * classification, the text the user reads, and the SINGLE lock -- because two
 * parallel adb runs against the same device give a confusing error instead of
 * a clear one (see the comment in apk.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "shell.h"

bool rilascio_tetto_superato(int voci, int file_totali)
{
    return voci > RIL_MAX_VOCI || file_totali > RIL_MAX_ALBERO;
}

/* --- Real drop: classify, then execute on a thread ----------------------- */

bool rilascio_prepara(HDROP h, Piano *p)
{
    UINT quante;
    UINT i;
    int voci = 0;

    if (!h || !p) {
        return false;
    }
    memset(p, 0, sizeof(*p));

    quante = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0);
    for (i = 0; i < quante; i++) {
        wchar_t largo[MAX_PATH];
        char stretto[MAX_PATH];
        DWORD attributi;
        bool cartella;

        if (DragQueryFileW(h, i, largo, MAX_PATH) == 0) {
            continue;
        }
        if (!file_nome_trasportabile(largo)) {
            /* Do NOT print the name in the log: printing it would convert it,
             * doing the very conversion we are refusing, and the line would
             * show a different name from what the user sees. Say WHICH entry,
             * not what it is called. */
            registro_riga(REG_GUSCIO, "drop: entry %u has a name this "
                          "channel cannot carry, skipping",
                          (unsigned)(i + 1));
            continue;
        }
        if (WideCharToMultiByte(CP_ACP, 0, largo, -1, stretto, MAX_PATH,
                                NULL, NULL) == 0) {
            registro_riga(REG_GUSCIO, "drop: entry %u does not convert, "
                          "skipping", (unsigned)(i + 1));
            continue;
        }

        voci++;
        if (rilascio_tetto_superato(voci, p->file_totali)) {
            registro_riga(REG_GUSCIO, "drop: more than %d entries, the WHOLE "
                          "drop refused: try again with fewer files",
                          RIL_MAX_VOCI);
            return false;
        }

        attributi = GetFileAttributesW(largo);
        cartella = (attributi != INVALID_FILE_ATTRIBUTES) &&
                   (attributi & FILE_ATTRIBUTE_DIRECTORY) != 0;

        if (!cartella && apk_e_apk(stretto)) {
            WIN32_FILE_ATTRIBUTE_DATA dati;

            snprintf(p->apk[p->voci_apk], MAX_PATH, "%s", stretto);
            if (GetFileAttributesExW(largo, GetFileExInfoStandard, &dati)) {
                p->byte_apk[p->voci_apk] =
                    ((long long)dati.nFileSizeHigh << 32) |
                    (long long)dati.nFileSizeLow;
            }
            p->voci_apk++;
            /* An APK's bytes do NOT go into p->byte: that total is what the
             * dialog announces as "copy N files (X)", and an app being
             * installed is not a file being copied. They are used only for the
             * timeout. */
            continue;
        }

        if (cartella) {
            int dentro = 0;
            long long byte = 0;
            RilAlbero esito = rilascio_percorri(largo,
                                               RIL_MAX_ALBERO - p->file_totali,
                                               &dentro, &byte);

            if (esito == RIL_ALBERO_TETTO) {
                registro_riga(REG_GUSCIO, "drop: more than %d files in the "
                              "dragged folders, the WHOLE drop refused",
                              RIL_MAX_ALBERO);
                return false;
            }
            if (esito == RIL_ALBERO_INCERTO) {
                /* Refusing is the only honest choice: adb would copy more
                 * than we counted, so the dialog would understate the truth
                 * and the timeout would be computed for less work than real. */
                registro_riga(REG_GUSCIO, "drop: cannot count all files "
                              "(folder too deep or unreadable). The entire "
                              "drop is refused: copying only part would "
                              "not match the confirmation dialog");
                return false;
            }
            p->file_totali += dentro;
            p->byte += byte;
            p->byte_file[p->voci_file] = byte;
            p->file_voce[p->voci_file] = dentro;
        } else {
            WIN32_FILE_ATTRIBUTE_DATA dati;

            if (GetFileAttributesExW(largo, GetFileExInfoStandard, &dati)) {
                long long byte = ((long long)dati.nFileSizeHigh << 32) |
                                 (long long)dati.nFileSizeLow;

                p->byte += byte;
                p->byte_file[p->voci_file] = byte;
            }
            p->file_totali++;
            p->file_voce[p->voci_file] = 1;
        }
        snprintf(p->file[p->voci_file], MAX_PATH, "%s", stretto);
        p->voci_file++;
    }

    if (p->voci_apk == 0 && p->voci_file == 0) {
        return false;
    }
    /* Folders containing no files (empty, or holding only other folders): the
     * count is ZERO and the dialog would have nothing to ask. Without this line
     * the drop would be a SILENT no-op, and previously an ignored drop always
     * produced a line -- in this product diagnostics are the log, so preserve
     * that property. */
    if (p->voci_apk == 0 && p->file_totali == 0) {
        registro_riga(REG_GUSCIO, "drop: the dragged folders contain no "
                                  "files, nothing to copy");
        return false;
    }
    return true;
}

typedef struct {
    const Config *c;
    Piano p;
} RilLavoro;

/* 0 = nothing in progress. Interlocked rather than a bool because check and
 * acquire must be ONE operation: between "if free" and "take it" a second drop
 * can land. And it is ONE lock for both actions: an install and a push in
 * parallel are the same case as two installs, and apk.c documents that two
 * parallel adb runs on the same device give a confusing error instead of a
 * clear one. */
static volatile LONG ril_in_corso;

static void esegui_un_push(const Config *c, const char *percorso,
                           long long byte, int file)
{
    char comando[MAX_PATH + 64];
    char uscita[2048];
    char esito[256];
    unsigned scadenza;

    if (!file_comando_push(comando, sizeof(comando), percorso)) {
        registro_riga(REG_GUSCIO, "drop: path too long, skipping %s",
                      percorso);
        return;
    }
    /* The timeout scales with the work: adb does not print progress to a
     * redirected pipe (measured, see app/misure/pf-misure-preliminari.md), so
     * there is no progress to watch and time is computed from bytes AND file
     * count -- a folder of small files costs per file, not per byte. */
    scadenza = adb_scadenza_trasferimento(byte, file);
    registro_riga(REG_GUSCIO, "drop: copying %s (%u s allowed)", percorso,
                  scadenza / 1000);
    uscita[0] = '\0';
    if (!adb_esegui_a_lungo(c, comando, uscita, sizeof(uscita), scadenza)) {
        /* Failed. Do NOT try to clean up: MEASURED, an adb killed mid-transfer
         * leaves no file in the guest, so there is nothing to remove. Other
         * failure modes have not been measured, so the product does NOT claim
         * it cleaned up: it just reports what adb answered. */
        if (adb_ultima_riga(uscita, esito, sizeof(esito))) {
            registro_riga(REG_GUSCIO, "drop: copy FAILED -- %s", esito);
        } else {
            registro_riga(REG_GUSCIO, "drop: copy of %s FAILED, and adb did "
                          "not say why", percorso);
        }
        return;
    }
    if (adb_ultima_riga(uscita, esito, sizeof(esito))) {
        registro_riga(REG_GUSCIO, "drop: %s", esito);
    } else {
        registro_riga(REG_GUSCIO, "drop: adb said nothing "
                                  "(device not connected?)");
    }
    /* NO MediaStore scan request, intentionally: MEASURED, a file copied into
     * /sdcard/Download shows up in MediaStore within four seconds ON ITS OWN,
     * because /sdcard is mounted by MediaProvider via FUSE and every write
     * passes through it. An extra command here would cost 100-300 ms per file
     * and nobody would know it is useless. Measurement caveat: entry into
     * MediaStore.Files is proven, not that a real mp3 gets typed into the audio
     * collection. */
}

static DWORD WINAPI ril_thread(LPVOID arg)
{
    RilLavoro *l = (RilLavoro *)arg;
    int i;

    /* ONE check per drop, not per file, and not out of generic caution.
     *
     * MEASURED on the live product: system_server died during an install
     * (known open bug, RuntimeException inside BinderProxy.transactNative),
     * Android recovered on its own, but the adb connection had dropped, and
     * the next drop replied "adb: error: connect failed: closed" -- a message
     * the user cannot act on. The guard in rilascio_avvia was not enough:
     * vm_stato() said VM_PRONTO, truthfully, because it tracks VM state, not
     * channel state.
     *
     * adb_pronto RECONNECTS on its own if the first getprop fails (see adb.c),
     * so no extra machinery is needed here: reuse what is already tested. It
     * runs on the thread, not in wndproc, because it costs 100-600 ms. */
    if (!adb_pronto(l->c)) {
        registro_riga(REG_GUSCIO, "drop: the guest is not answering adb, "
                      "nothing copied. If Android has just recovered from a "
                      "crash, try again in a few seconds");
        free(l);
        InterlockedExchange(&ril_in_corso, 0);
        return 0;
    }

    /* Install FIRST: when dropping an app and its data, that is the right
     * order, and an app without data is an understandable state while data
     * without the app is not. */
    for (i = 0; i < l->p.voci_apk; i++) {
        char comando[MAX_PATH + 32];
        char uscita[2048];
        char esito[256];

        if (!apk_comando(comando, sizeof(comando), l->p.apk[i])) {
            registro_riga(REG_GUSCIO, "drop: path too long, skipping "
                          "%s", l->p.apk[i]);
            continue;
        }
        registro_riga(REG_GUSCIO, "drop: installing %s", l->p.apk[i]);
        uscita[0] = '\0';
        /* Long timeout, not raw: a large APK blows past the 20 s absolute cap
         * and used to be killed mid-install -- a latent bug in the previous
         * drop code, closed here.
         *
         * NOTE: THE FORMULA IS MEASURED ON push, NOT ON install: install time
         * is dominated by verification and dexopt, which do not scale with APK
         * bytes alone. Both terms (bytes and file count) stay a reasonable
         * overestimate -- 20 s base plus APK transfer time -- but nobody has
         * measured how long dexopt takes on this machine. If an install gets
         * killed mid-way, this comment shows that number was not measured for
         * it. */
        adb_esegui_a_lungo(l->c, comando, uscita, sizeof(uscita),
                           adb_scadenza_trasferimento(l->p.byte_apk[i], 1));
        /* Look at OUTPUT, not exit code: adb install exits 0 even when it
         * prints Failure. */
        if (adb_ultima_riga(uscita, esito, sizeof(esito))) {
            registro_riga(REG_GUSCIO, "drop: %s", esito);
        } else {
            registro_riga(REG_GUSCIO, "drop: adb said nothing "
                                      "(device not connected?)");
        }
    }

    for (i = 0; i < l->p.voci_file; i++) {
        esegui_un_push(l->c, l->p.file[i], l->p.byte_file[i],
                       l->p.file_voce[i]);
    }

    free(l);
    InterlockedExchange(&ril_in_corso, 0);
    return 0;
}

bool rilascio_avvia(const Config *c, const Piano *p, VmStato stato)
{
    RilLavoro *l;
    HANDLE t;

    if (!c || !p || (p->voci_apk == 0 && p->voci_file == 0)) {
        return false;
    }
    /* THE GUARD. Before this check, dropping during startup launched adb
     * against a device that did not exist and the user saw "device not found"
     * with no hint to retry in twenty seconds. The state is PASSED IN: this
     * module does not call vm_stato(), so it has no dependency on the state
     * machine and the guard can be tested without linking it. */
    if (stato != VM_PRONTO) {
        registro_riga(REG_GUSCIO, "drop: Android is not ready yet, "
                                  "try again when the phase says ready");
        return false;
    }
    if (InterlockedCompareExchange(&ril_in_corso, 1, 0) != 0) {
        registro_riga(REG_GUSCIO, "drop: a transfer is already in "
                                  "progress");
        return false;
    }
    l = (RilLavoro *)calloc(1, sizeof(*l));
    if (!l) {
        InterlockedExchange(&ril_in_corso, 0);
        return false;
    }
    l->c = c;
    /* COPY the Piano: the caller's lives on wndproc's stack, which dies as
     * soon as the message returns -- almost certainly before adb answers. */
    l->p = *p;
    t = CreateThread(NULL, 0, ril_thread, l, 0, NULL);
    if (!t) {
        free(l);
        InterlockedExchange(&ril_in_corso, 0);
        registro_riga(REG_GUSCIO, "drop: could not start the "
                                  "thread");
        return false;
    }
    /* Close the handle right away: the thread keeps running and nobody waits
     * on it. Holding it open without ever waiting would be a silent leak. */
    CloseHandle(t);
    return true;
}

/* Maximum recursion depth. Deeper trees are not traversed: recursion lives on
 * wndproc's stack, and MAX_PATH hits a practical limit much sooner. */
#define RIL_PROFONDITA 32

/* WHY _snwprintf IS CHECKED AS "n < 0 || n >= MAX_PATH" AND NOT JUST "n < 0".
 * VERIFIED on this toolchain with a test program: when output fills the buffer
 * EXACTLY, _snwprintf returns count (not negative) and writes NO terminator.
 * Checking only negative let a MAX_PATH-character path through unterminated,
 * and recursion read past the buffer: garbage path, failing FindFirstFileW,
 * and a silently undercounted tree. */
static bool scrivi_percorso(wchar_t *dest, const wchar_t *fmt,
                            const wchar_t *a, const wchar_t *b)
{
    int n = b ? _snwprintf(dest, MAX_PATH, fmt, a, b)
              : _snwprintf(dest, MAX_PATH, fmt, a);

    if (n < 0 || n >= MAX_PATH) {
        dest[0] = L'\0';
        return false;
    }
    return true;
}

/* Worst of two outcomes: INCERTO beats TETTO, which beats COMPLETO. Keeps an
 * uncertain branch from being masked by a branch that only hit the cap. */
static RilAlbero peggiore(RilAlbero a, RilAlbero b)
{
    if (a == RIL_ALBERO_INCERTO || b == RIL_ALBERO_INCERTO) {
        return RIL_ALBERO_INCERTO;
    }
    if (a == RIL_ALBERO_TETTO || b == RIL_ALBERO_TETTO) {
        return RIL_ALBERO_TETTO;
    }
    return RIL_ALBERO_COMPLETO;
}

static RilAlbero percorri_da(const wchar_t *cartella, int tetto, int profondita,
                             int *file, long long *byte)
{
    wchar_t modello[MAX_PATH];
    WIN32_FIND_DATAW trovato;
    HANDLE h;
    RilAlbero esito = RIL_ALBERO_COMPLETO;

    if (profondita > RIL_PROFONDITA) {
        /* Not "zero files": files further down exist and adb would copy them. */
        return RIL_ALBERO_INCERTO;
    }
    if (!scrivi_percorso(modello, L"%s\\*", cartella, NULL)) {
        return RIL_ALBERO_INCERTO;
    }
    h = FindFirstFileW(modello, &trovato);
    if (h == INVALID_HANDLE_VALUE) {
        /* Missing or unreadable folder. An EMPTY folder does not land here:
         * with "\*" enumeration still finds "." and "..". So this branch means
         * "could not count", not "nothing was there". */
        return RIL_ALBERO_INCERTO;
    }
    do {
        wchar_t figlio[MAX_PATH];

        if (wcscmp(trovato.cFileName, L".") == 0 ||
            wcscmp(trovato.cFileName, L"..") == 0) {
            continue;
        }
        /* Links are skipped: a junction pointing to an ancestor would make
         * this recursion run forever. LOG IT, because what adb push does with
         * a reparse point is unmeasured: if it followed one, it would copy
         * more than we announced. */
        if (trovato.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            registro_riga(REG_GUSCIO, "drop: skipping a link inside the "
                          "folder. If adb followed it, it would copy more than "
                          "the dialog announced");
            continue;
        }
        if (!scrivi_percorso(figlio, L"%s\\%s", cartella, trovato.cFileName)) {
            /* Skipping silently would mean undercounting. */
            esito = RIL_ALBERO_INCERTO;
            break;
        }
        if (trovato.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            RilAlbero sotto = percorri_da(figlio, tetto, profondita + 1, file,
                                          byte);

            if (sotto != RIL_ALBERO_COMPLETO) {
                esito = peggiore(esito, sotto);
                break;
            }
            continue;
        }
        (*file)++;
        *byte += ((long long)trovato.nFileSizeHigh << 32) |
                 (long long)trovato.nFileSizeLow;
        if (*file > tetto) {
            esito = peggiore(esito, RIL_ALBERO_TETTO);
            break;
        }
    } while (FindNextFileW(h, &trovato));
    FindClose(h);
    return esito;
}

RilAlbero rilascio_percorri(const wchar_t *cartella, int tetto, int *file,
                            long long *byte)
{
    if (!file || !byte) {
        return RIL_ALBERO_INCERTO;
    }
    *file = 0;
    *byte = 0;
    if (!cartella) {
        return RIL_ALBERO_INCERTO;
    }
    return percorri_da(cartella, tetto, 0, file, byte);
}

int rilascio_taglia(char *dest, int max, long long byte)
{
    static const char *unita[] = { "KB", "MB", "GB", "TB" };
    long long soglia = 1024;
    int i;
    int n;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (byte < 0) {
        byte = 0;
    }
    if (byte < 1024) {
        n = snprintf(dest, (size_t)max, "%lld %s", byte,
                     byte == 1 ? "byte" : "bytes");
        if (n < 0 || n >= max) {
            dest[0] = '\0';
            return 0;
        }
        return n;
    }
    /* Climb until the value is below 1024 in the current unit. One decimal
     * digit only: the reader needs to judge if it is big, not do arithmetic. */
    for (i = 0; i < 3; i++) {
        if (byte < soglia * 1024) {
            break;
        }
        soglia *= 1024;
    }
    n = snprintf(dest, (size_t)max, "%lld.%lld %s", byte / soglia,
                 (byte % soglia) * 10 / soglia, unita[i]);
    if (n < 0 || n >= max) {
        dest[0] = '\0';
        return 0;
    }
    return n;
}

int rilascio_messaggio(char *dest, int max, const Piano *p)
{
    char taglia[32];
    int n;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (!p || (p->voci_apk == 0 && p->file_totali == 0)) {
        /* A dialog asking permission to do nothing is not shown. */
        return 0;
    }
    rilascio_taglia(taglia, sizeof(taglia), p->byte);

    /* The dialog distinguishes singular and plural for both actions. */
    if (p->file_totali == 0) {
        n = snprintf(dest, (size_t)max, "Install %d %s in Android?",
                     p->voci_apk,
                     p->voci_apk == 1 ? "app" : "apps");
    } else if (p->voci_apk == 0) {
        n = snprintf(dest, (size_t)max,
                     "Copy %d %s (%s) to /sdcard/Download?\n\n%s",
                     p->file_totali, p->file_totali == 1 ? "file" : "files",
                     taglia, RIL_AVVISO);
    } else {
        n = snprintf(dest, (size_t)max,
                     "Install %d %s and copy %d %s (%s) to Android?"
                     "\n\n%s",
                     p->voci_apk,
                     p->voci_apk == 1 ? "app" : "apps",
                     p->file_totali, p->file_totali == 1 ? "file" : "files",
                     taglia, RIL_AVVISO);
    }
    if (n < 0 || n >= max) {
        /* A truncated message would ask permission for less than it is about
         * to do: better no dialog, and the caller does not install. */
        dest[0] = '\0';
        return 0;
    }
    return n;
}
