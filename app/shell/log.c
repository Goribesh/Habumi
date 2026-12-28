/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* log.c -- the log sink.
 *
 * WHY IT IS ITS OWN MODULE and not part of window.c: three sources write here
 * -- guest serial, QEMU stderr, shell decisions -- and only one displays them.
 * Keeping them separate lets us verify COLLECTION without opening a window, and
 * in this project every VM test costs two minutes of boot.
 *
 * WHY A RING AND NOT A GROWING LIST: a long session produces tens of thousands
 * of serial lines nobody will re-read. The ring keeps the latest ones and
 * allocates no runtime memory, so it has no way to fail.
 *
 * WHY registro_nuove CONSUMES: the window calls it on a timer. If it returned
 * everything on every call, the panel would duplicate its own contents every
 * time -- a bug visible only after a few seconds of use, i.e., too late. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

#define REG_RIGHE     4096
#define REG_LUNGHEZZA 256

/* Where the file copy goes. Next to the guest serial log, which the product
 * already writes there: anyone diagnosing wants both in the same folder.
 * Relative path because the shell runs with cwd at the project root -- the same
 * assumption as the images on QEMU's command line (see vm_argomenti). Override
 * GUSCIO_REGISTRO_FILE to move it. */
#define REG_FILE_DEFAULT "guest/logs/shell.log"

static char reg_anello[REG_RIGHE][REG_LUNGHEZZA];
static int reg_scritte;              /* total lines written so far */
static int reg_consegnate;           /* how far the reader has gotten */
static CRITICAL_SECTION reg_lucchetto;
static bool reg_aperto;

/* THE FILE COPY EXISTS BECAUSE THE PANEL DIES WITH THE PROCESS.
 *
 * MEASURED: during a Venus test, QEMU died. The reason was in its stderr, which
 * the shell collects here and shows in the panel -- and the panel closed along
 * with the process. The information was captured and lost at the same instant,
 * and getting it back took another boot.
 *
 * WHY IT FLUSHES ON EVERY LINE, which is the point, not a detail: a buffered
 * file loses the very LAST lines when the process dies badly -- i.e., the ones
 * that say why. The cost is one fflush per log line; the gain is that the worst
 * case becomes diagnosable. Without flushing, this file would give the same
 * illusion as before with more code.
 *
 * WHY RELATIVE TIME instead of wall clock: someone reading after a crash wants
 * to know WHEN during boot, to align with guest serial, which also counts from
 * its own start. Time of day lines up with nothing. */
static FILE *reg_file;
static ULONGLONG reg_avvio_ms;

/* Creates the parent folders leading to "percorso" if they do not exist yet.
 *
 * Needed because in the dev tree guest/logs has always existed -- builds put
 * it there -- whereas in the RELEASE PACKAGE it does not: it contains only the
 * files listed in contenuto.txt, and an empty log folder is not a file.
 * Measured by unpacking the release into a fresh folder: the fopen below failed,
 * and the product ran WITH NO LOG. The log is the very file we ask users for
 * when reporting a problem, and what diagnosed the silent double-click -- losing
 * it on someone else's install loses it right where it is needed.
 *
 * CreateDirectoryA does not create parents: on "guest/logs" with "guest"
 * missing it fails with ERROR_PATH_NOT_FOUND. So walk the path piece by piece.
 * archivio_ruota benefits too: its "guest/logs/archive" failed for the same
 * reason.
 *
 * Returns nothing and does not complain: we are inside registro_apri, the log
 * is not open yet and cannot complain about itself. If creation fails, fopen
 * will fail as before and startup continues anyway -- a diagnostic aid that
 * blocked startup would be worse than its absence, the same rule written below. */
static void reg_crea_cartelle(const char *percorso)
{
    char copia[MAX_PATH];
    size_t i;

    if (!percorso || !*percorso) {
        return;
    }
    if (strlen(percorso) >= sizeof(copia)) {
        return;
    }
    strcpy(copia, percorso);

    /* Start at 1: an absolute path starts with "\" or "/", and trying to create
     * the root makes no sense. The last segment is the FILE NAME and must not
     * be created as a folder, so the loop does not inspect the terminator. */
    for (i = 1; copia[i] != '\0'; i++) {
        if (copia[i] == '/' || copia[i] == '\\') {
            char segno = copia[i];

            copia[i] = '\0';
            /* "C:" alone is not a creatable folder and does not need creating. */
            if (!(i == 2 && copia[1] == ':')) {
                CreateDirectoryA(copia, NULL);
            }
            copia[i] = segno;
        }
    }
}

/* The lock is not caution: the thread reading QEMU's stderr writes here while
 * the main thread reads to display. It is the only point in the shell where two
 * threads meet, and that is why it is the only lock. */
void registro_apri(void)
{
    if (reg_aperto) {
        return;
    }
    InitializeCriticalSection(&reg_lucchetto);
    reg_scritte = 0;
    reg_consegnate = 0;
    reg_avvio_ms = GetTickCount64();

    /* "w" and not "a": a log that accumulates across sessions makes a message
     * from two boots ago look new -- the "stale logs mislead" trap already
     * documented in qemu/HOST-WINDOW.md, avoided here by construction instead
     * of telling the user to check mtime.
     *
     * If it does not open, do NOTHING, and specifically do not log it: the log
     * is where logging happens and cannot complain about itself. A diagnostic
     * aid that stopped the product from starting would be worse than its
     * absence. */
    {
        const char *percorso = getenv("GUSCIO_REGISTRO_FILE");
        SYSTEMTIME ora;

        if (!percorso || !*percorso) {
            percorso = REG_FILE_DEFAULT;
        }
        /* Move the previous run's log before reopening: the "w" above used to
         * destroy it, and with it the only on-disk trace of a rare crash. The
         * active file stays clean as before -- only the previous one survives.
         *
         * The outcome is NOT logged, intentionally: we are inside
         * registro_apri, the log is not open yet, and cannot complain about
         * itself. If archiving fails, the active file is still deleted and
         * startup continues. */
        /* First of all: without the folders, both archiving and fopen fail
         * silently (see reg_crea_cartelle above). */
        reg_crea_cartelle(percorso);
        GetLocalTime(&ora);
        archivio_ruota(percorso, ARCH_CARTELLA, "shell", ARCH_QUANTI,
                       &ora);
        reg_file = fopen(percorso, "w");
        /* The log stays open for the whole session, and is the first file
         * archivio_ruota must be able to move on the next launch. If QEMU or
         * the adb server inherited a copy, that rotation would fail and the new
         * session would append to the old one. See archivio_non_ereditare in
         * shell.h. */
        archivio_non_ereditare(reg_file);
    }
    reg_aperto = true;
}

void registro_chiudi(void)
{
    if (!reg_aperto) {
        return;
    }
    /* A later step adds a thread reading QEMU's stderr and writing here via
     * registro_riga: it may be inside EnterCriticalSection right as the window
     * closes. Destroying a critical section owned by another thread is
     * undefined behavior in the Win32 API. Acquire the lock, mark closed
     * INSIDE the critical section, release, and destroy only afterward. */
    EnterCriticalSection(&reg_lucchetto);
    reg_aperto = false;
    /* Close the file INSIDE the critical section for the same reason
     * reg_aperto is marked here: QEMU's stderr thread may be inside
     * registro_riga right now, and closing its FILE out from under it would
     * write to a freed pointer. */
    if (reg_file) {
        fclose(reg_file);
        reg_file = NULL;
    }
    LeaveCriticalSection(&reg_lucchetto);
    DeleteCriticalSection(&reg_lucchetto);
}

static const char *reg_prefisso(RegSorgente s)
{
    switch (s) {
    case REG_QEMU:  return "[qemu]  ";
    case REG_GUEST: return "[guest] ";
    default:        return "[shell]";
    }
}

void registro_riga(RegSorgente sorgente, const char *fmt, ...)
{
    va_list ap;
    char *dest;
    int n;

    if (!reg_aperto) {
        return;
    }
    EnterCriticalSection(&reg_lucchetto);
    dest = reg_anello[reg_scritte % REG_RIGHE];
    n = snprintf(dest, REG_LUNGHEZZA, "%s ", reg_prefisso(sorgente));
    if (n < 0 || n >= REG_LUNGHEZZA) {
        n = 0;
    }
    va_start(ap, fmt);
    vsnprintf(dest + n, (size_t)(REG_LUNGHEZZA - n), fmt, ap);
    va_end(ap);
    reg_scritte++;
    /* The file copy, prefixed with elapsed time. INSIDE the critical section
     * because two threads write here, and unprotected fprintf to the same FILE
     * from two threads interleaves lines. fflush is what makes the file useful
     * when the process dies badly: see the comment above reg_file. */
    if (reg_file) {
        fprintf(reg_file, "[%6llu ms] %s\n",
                (unsigned long long)(GetTickCount64() - reg_avvio_ms), dest);
        fflush(reg_file);
    }
    /* If the reader fell too far behind, the oldest lines were overwritten:
     * advance its cursor instead of handing out garbage. */
    if (reg_scritte - reg_consegnate > REG_RIGHE) {
        reg_consegnate = reg_scritte - REG_RIGHE;
    }
    LeaveCriticalSection(&reg_lucchetto);
}

int registro_nuove(char *buf, int max)
{
    int scritti = 0;

    if (!reg_aperto || max <= 1) {
        if (max > 0) {
            buf[0] = '\0';
        }
        return 0;
    }
    buf[0] = '\0';
    EnterCriticalSection(&reg_lucchetto);
    while (reg_consegnate < reg_scritte) {
        const char *riga = reg_anello[reg_consegnate % REG_RIGHE];
        int len = (int)strlen(riga);

        /* +2 for "\r\n", +1 for the terminator. If it does not fit and
         * something was already copied in this call, stop without consuming:
         * the next call will find it with an empty buffer. */
        if (scritti + len + 3 > max) {
            if (scritti == 0) {
                /* Nothing fit in THIS call yet: stopping without consuming
                 * would make the next call hit the exact same line and the exact
                 * same condition forever -- a silent panel stall, not a delay.
                 * Copy truncated what fits (progress matters more than the full
                 * line), CONSUME it anyway, and mark the cut with "..." because
                 * a silently cut line is another lie to the panel reader. */
                int disponibile = max - 1;   /* space for text, excluding terminator */

                if (disponibile > 3) {
                    int copiati = disponibile - 3;
                    if (copiati > len) {
                        copiati = len;
                    }
                    memcpy(buf, riga, (size_t)copiati);
                    memcpy(buf + copiati, "...", 3);
                    scritti = copiati + 3;
                } else {
                    /* Buffer too small even for the ellipsis: copy what fits,
                     * without faking an ellipsis. */
                    memcpy(buf, riga, (size_t)disponibile);
                    scritti = disponibile;
                }
                reg_consegnate++;
            }
            break;
        }
        memcpy(buf + scritti, riga, (size_t)len);
        scritti += len;
        buf[scritti++] = '\r';
        buf[scritti++] = '\n';
        reg_consegnate++;
    }
    buf[scritti] = '\0';
    LeaveCriticalSection(&reg_lucchetto);
    return scritti;
}
