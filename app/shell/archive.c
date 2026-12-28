/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* archive.c -- preserve the previous run's file instead of destroying it.
 *
 * WHY IT EXISTS, and it is not generic caution. Two shell files start clean on
 * every launch, for two good, documented reasons:
 *   - guest serial log (vm.c): cleared in vm_apri, otherwise a two-hour-old
 *     "boot_completed" is read as if it just happened;
 *   - shell log (log.c): opened with "w", otherwise a message from the
 *     previous launch is mistaken for a new one.
 * Together they make a RARE fault impossible to investigate. system_server died
 * during an install, and the kernel line naming the right pid existed: it was
 * lost on the next reboot, leaving only the lines someone had copied by hand.
 * With a bug that happens once every few hours, each lost occurrence costs a
 * full reproduction.
 *
 * THIS MODULE DOES NOT CHANGE THOSE TWO REASONS: the ACTIVE file still starts
 * clean on every launch. Only the previous one is moved instead of deleted.
 *
 * WHY ITS OWN MODULE AND NOT TWO COPIES: there are two callers, vm.c and
 * log.c. In this shell adb.exe's path was built in two places and the two
 * copies had ALREADY diverged when review found them. One implementation, like
 * guscio_percorso_accanto.
 */
#include <stdio.h>
#include <string.h>
#include <io.h>       /* _get_osfhandle, for archivio_non_ereditare */
#include <windows.h>
#include "shell.h"

int archivio_nome(char *dest, int max, const char *cartella,
                  const char *prefisso, const SYSTEMTIME *ora)
{
    int n;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (!cartella || !prefisso || !ora) {
        return 0;
    }
    /* YEAR-MONTH-DAY then time, zero-padded: so ALPHABETICAL order is
     * chronological order, and pruning the oldest becomes "delete the first"
     * instead of comparing dates. Without leading zeros "9" would sort after
     * "10" and pruning would throw away the wrong file. */
    n = snprintf(dest, (size_t)max, "%s\\%s-%04u%02u%02u-%02u%02u%02u.log",
                 cartella, prefisso, (unsigned)ora->wYear,
                 (unsigned)ora->wMonth, (unsigned)ora->wDay,
                 (unsigned)ora->wHour, (unsigned)ora->wMinute,
                 (unsigned)ora->wSecond);
    if (n < 0 || n >= max) {
        /* A truncated name is not a missing name: it is a DIFFERENT name, and
         * would archive elsewhere or overwrite something else. */
        dest[0] = '\0';
        return 0;
    }
    return n;
}

/* Deletes the oldest until at most `quanti` remain.
 *
 * Keeps no list: scans, finds the alphabetically SMALLEST name (which by
 * naming format is the oldest) and deletes it, repeating. With caps around ten
 * files it is cheaper than sorting an array, and above all has no implicit
 * limit on how many files it can handle -- a hand-sized array would, and it
 * would be the kind of limit nobody remembers. */
static void pota(const char *cartella, const char *prefisso, int quanti)
{
    for (;;) {
        char modello[MAX_PATH];
        char minimo[MAX_PATH];
        WIN32_FIND_DATAA t;
        HANDLE h;
        int trovati = 0;

        if (snprintf(modello, sizeof(modello), "%s\\%s-*.log", cartella,
                     prefisso) >= (int)sizeof(modello)) {
            return;
        }
        minimo[0] = '\0';
        h = FindFirstFileA(modello, &t);
        if (h == INVALID_HANDLE_VALUE) {
            return;
        }
        do {
            if (t.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                continue;
            }
            trovati++;
            if (!minimo[0] || strcmp(t.cFileName, minimo) < 0) {
                snprintf(minimo, sizeof(minimo), "%s", t.cFileName);
            }
        } while (FindNextFileA(h, &t));
        FindClose(h);

        if (trovati <= quanti || !minimo[0]) {
            return;
        }
        {
            char vittima[MAX_PATH];

            if (snprintf(vittima, sizeof(vittima), "%s\\%s", cartella, minimo)
                >= (int)sizeof(vittima)) {
                return;
            }
            if (!DeleteFileA(vittima)) {
                /* If it cannot be deleted, stop: retrying would loop forever
                 * on the same file. */
                return;
            }
        }
    }
}

bool archivio_ruota(const char *percorso, const char *cartella,
                    const char *prefisso, int quanti, const SYSTEMTIME *ora)
{
    char nome[MAX_PATH];
    int tentativo;

    if (!percorso || !cartella || !prefisso || !ora) {
        return false;
    }
    if (GetFileAttributesA(percorso) == INVALID_FILE_ATTRIBUTES) {
        /* Very first launch: nothing to keep. Not an error, and do not create
         * an empty folder for nothing. */
        return false;
    }
    if (quanti <= 0) {
        /* "No archives wanted": revert to pre-module behavior -- delete the
         * active file and create no folder. Lets us back out without removing
         * the code. */
        return DeleteFileA(percorso) ? true : false;
    }

    if (!CreateDirectoryA(cartella, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        /* Could not create the folder: do NOT lose startup over this. Delete
         * as before -- lose the evidence, not the session. The caller can tell
         * from the return value. */
        DeleteFileA(percorso);
        return false;
    }

    /* The name has one-second resolution and two starts in the same second are
     * possible -- the shell retries startup up to three times when the kernel
     * hangs. MoveFileA fails if the destination exists, and
     * MOVEFILE_REPLACE_EXISTING would destroy the very evidence we are keeping:
     * so append a suffix. */
    if (archivio_nome(nome, sizeof(nome), cartella, prefisso, ora) == 0) {
        DeleteFileA(percorso);
        return false;
    }
    for (tentativo = 1; tentativo <= 9; tentativo++) {
        if (MoveFileA(percorso, nome)) {
            pota(cartella, prefisso, quanti);
            return true;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS &&
            GetLastError() != ERROR_FILE_EXISTS) {
            break;
        }
        if (snprintf(nome, sizeof(nome),
                     "%s\\%s-%04u%02u%02u-%02u%02u%02u-%d.log", cartella,
                     prefisso, (unsigned)ora->wYear, (unsigned)ora->wMonth,
                     (unsigned)ora->wDay, (unsigned)ora->wHour,
                     (unsigned)ora->wMinute, (unsigned)ora->wSecond,
                     tentativo + 1) >= (int)sizeof(nome)) {
            break;
        }
    }
    /* Could not move: delete it, because an active file surviving launch is
     * the "two-hour-old boot_completed" trap that these two files avoid by
     * construction. Losing evidence is less bad than reading stale data as
     * fresh. */
    DeleteFileA(percorso);
    return false;
}

/* See shell.h for why. Lives HERE and not in file.c because it is the exact
 * bug that stops archivio_ruota from doing its job: a handle inherited by a
 * surviving child makes that file impossible to move or delete. */
void archivio_non_ereditare(FILE *f)
{
    HANDLE h;

    if (!f) {
        return;
    }
    h = (HANDLE)_get_osfhandle(_fileno(f));
    if (h == INVALID_HANDLE_VALUE || h == NULL) {
        return;
    }
    /* Return value is ignored: if it fails there is nothing useful to do here,
     * and stopping startup over it would be worse than the bug it avoids.
     * Anyone wanting certainty verifies it, and test-archive.c does so with
     * GetHandleInformation. */
    SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
}
