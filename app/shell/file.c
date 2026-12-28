/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* file.c -- what is copied into the guest, and how.
 *
 * WHY A SEPARATE MODULE: drag-and-drop belongs to the window, but "which name
 * this channel can carry" and "what command is built" are decisions that fail
 * silently, and in a separate file they are tested without opening a window or
 * starting a VM. drop.c orchestrates; this module does not know dialogs,
 * threads, or APKs exist.
 */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

/* The trailing slash is NOT cosmetic: with "push X /sdcard/Download" and the
 * folder missing, adb creates a FILE named Download, and the file "arrives"
 * under a name no app will find. With the slash, adb knows the target is a
 * folder. The negative test in test-file.c protects this line. */
#define FILE_BERSAGLIO "/sdcard/Download/"

bool file_nome_trasportabile(const wchar_t *nome)
{
    BOOL sostituito = FALSE;
    int n;

    if (!nome) {
        return false;
    }
    /* WC_NO_BEST_FIT_CHARS is the half that matters: without it, Windows
     * "helps" by substituting look-alikes (an accented letter becomes its base,
     * an ideograph becomes '?') and the substitution would NOT be reported. The
     * file would arrive in the guest under a DIFFERENT name than the user sees,
     * which is worse than not arriving: no error, and a file you cannot find.
     *
     * NULL is passed as destination because conversion is not needed here, only
     * whether anything would be lost: with cbMultiByte at 0, WideCharToMultiByte
     * measures instead of converting. */
    n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, nome, -1,
                            NULL, 0, NULL, &sostituito);
    return n > 0 && !sostituito;
}

int file_comando_push(char *dest, int max, const char *percorso)
{
    int n;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (!percorso || !percorso[0]) {
        return 0;
    }
    n = snprintf(dest, (size_t)max, "push \"%s\" \"%s\"", percorso,
                 FILE_BERSAGLIO);
    if (n < 0 || n >= max) {
        /* A truncated command is not a missing command: it is a DIFFERENT
         * command, and would copy elsewhere or nothing. */
        dest[0] = '\0';
        return 0;
    }
    return n;
}
