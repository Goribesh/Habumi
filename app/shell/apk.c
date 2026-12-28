/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* apk.c -- what counts as an APK, and how to install it.
 *
 * WHY A SEPARATE MODULE: drag-and-drop belongs to the window, but "what is an
 * APK" and "what command is built" are decisions that can fail silently, and
 * in a separate file they are tested without opening a window or starting a VM.
 * window.c stays where the message is RECEIVED; drop.c orchestrates.
 */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

bool apk_e_apk(const char *percorso)
{
    size_t n;
    const char *coda;

    if (!percorso) {
        return false;
    }
    n = strlen(percorso);
    /* More than four characters, not at least four: ".apk" alone is a bare
     * extension without a name, not a file to install. */
    if (n <= 4) {
        return false;
    }
    coda = percorso + n - 4;
    /* Case-insensitive comparison because Windows is: GIOCO.APK is the same
     * file as gioco.apk. Written by hand instead of stricmp to avoid locale
     * dependence, which would change the answer on a letter like Turkish i. */
    return coda[0] == '.'
        && (coda[1] == 'a' || coda[1] == 'A')
        && (coda[2] == 'p' || coda[2] == 'P')
        && (coda[3] == 'k' || coda[3] == 'K');
}

int apk_comando(char *dest, int max, const char *percorso)
{
    int n;

    if (!dest || max <= 0 || !percorso) {
        return 0;
    }
    n = snprintf(dest, (size_t)max, "install -r \"%s\"", percorso);
    if (n < 0 || n >= max) {
        /* A truncated command is not a missing command: it is a DIFFERENT
         * command, and would install the wrong file or none. */
        dest[0] = '\0';
        return 0;
    }
    return n;
}

/* THE THREAD AND LOCK NO LONGER LIVE HERE. They moved to drop.c when
 * drag-and-drop learned to copy files as well as install apps: an install and
 * a push in parallel on the same device cause the same failure as two installs
 * in parallel -- a confusing error instead of a clear one -- and with two
 * separate locks (one here, one there) that case would have been reachable.
 * One lock, in one place, for both actions.
 *
 * The two pure decisions remain here: what is an APK, and what command is
 * built. They are tested without opening a window or starting a VM. */
