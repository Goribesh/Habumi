/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* pipe.c -- the channel from the shell to QEMU.
 *
 * Four commands: resolution (for rotation) and the three keymap commands
 * (load, off, learn). All share the same pipe open and error diagnostics --
 * tubo_apri and tubo_scrivi below -- because that logic is identical for each
 * and should not be written four times: the same "do not make a third copy"
 * lesson as guscio_percorso_accanto (see shell.h) applies here too. */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

#define TUBO_NOME "\\\\.\\pipe\\HabumiShell.commands"

/* Opens the single instance of the command pipe, diagnosing the RIGHT cause on
 * failure: ERROR_FILE_NOT_FOUND (2) means the pipe does not exist at all --
 * this is the old QEMU, without the pipe. ERROR_PIPE_BUSY (231) means the
 * opposite: the pipe exists, but its sole instance is busy (for instance
 * because the QEMU side has not re-armed it after the previous command) --
 * QEMU is not at fault. A message that always named the same cause would send
 * investigators down the wrong path, which is worse than a generic message. */
static HANDLE tubo_apri(void)
{
    HANDLE t = CreateFileA(TUBO_NOME, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                           0, NULL);

    if (t == INVALID_HANDLE_VALUE) {
        DWORD errore = GetLastError();

        if (errore == ERROR_FILE_NOT_FOUND) {
            registro_riga(REG_GUSCIO, "the command pipe does not exist (2): "
                          "is this the old QEMU, without the pipe?");
        } else if (errore == ERROR_PIPE_BUSY) {
            registro_riga(REG_GUSCIO, "the command pipe is busy (231): "
                          "the QEMU-side instance has not re-armed yet, "
                          "so this is not the old QEMU");
        } else {
            registro_riga(REG_GUSCIO, "the command pipe is not answering, "
                          "Windows error %lu", errore);
        }
    }
    return t;
}

/* Opens, writes n bytes of command, and closes. true only if ALL bytes reached
 * the pipe. Open-failure diagnostics are already logged (tubo_apri above):
 * this function does not add a second line, consistent with every command
 * sharing it. */
static bool tubo_scrivi(const char *comando, int n)
{
    HANDLE t = tubo_apri();
    DWORD scritti = 0;

    if (t == INVALID_HANDLE_VALUE) {
        return false;
    }
    WriteFile(t, comando, (DWORD)n, &scritti, NULL);
    CloseHandle(t);
    return scritti == (DWORD)n;
}

bool tubo_risoluzione(int w, int h)
{
    char comando[64];
    int n = snprintf(comando, sizeof(comando), "risoluzione %d %d\n", w, h);

    return tubo_scrivi(comando, n);
}

bool tubo_risoluzione_ruotata(int w, int h, unsigned rotazione)
{
    char comando[64];
    if (rotazione > 3) {
        return false;
    }
    int n = snprintf(comando, sizeof(comando), "risoluzione %d %d %u\n",
                     w, h, rotazione);
    return tubo_scrivi(comando, n);
}

bool tubo_mappa_carica(const char *percorso)
{
    char comando[MAX_PATH + 32];
    int n = snprintf(comando, sizeof(comando), "mappa carica %s\n", percorso);

    return tubo_scrivi(comando, n);
}

bool tubo_mappa_spegni(void)
{
    static const char comando[] = "mappa spegni\n";

    return tubo_scrivi(comando, (int)strlen(comando));
}

bool tubo_mappa_impara(const char *tipo, const char *percorso)
{
    char comando[MAX_PATH + 32];
    int n = snprintf(comando, sizeof(comando), "mappa impara %s %s\n", tipo,
                     percorso);

    return tubo_scrivi(comando, n);
}
