/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* data.c -- create the empty /data when missing.
 *
 * WHY ITS OWN MODULE: file.c covers what is copied into the guest via adb (see
 * the comment at the top of that file), not extracting a local archive with
 * tar.exe. Mixing the two in a file with a different title would blur the
 * boundary instead of clarifying it.
 *
 * WHY IT IS NEEDED. No project script generates data.img: the initramfs does a
 * bare mount on that file and stops if it fails, and until now it had to be
 * created manually from WSL with mke2fs -- impossible to ask of someone
 * installing the product. An empty 4 GiB ext4 compressed weighs 4.2 MB
 * (MEASURED, not estimated: runtime/empty-data.zip), so it ships inside the
 * product and is extracted here the first time it is missing.
 *
 * ZIP AND NOT GZIP: Windows has no API to decompress gzip, whereas tar.exe --
 * shipped with Windows 11 -- reads zips, and is already a declared dependency
 * for extracting the system image. One dependency instead of two. */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

int dati_comando_estrai(char *dest, int max, const char *archivio,
                        const char *cartella_temp)
{
    int n;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (!archivio || !archivio[0] || !cartella_temp || !cartella_temp[0]) {
        return 0;
    }
    n = snprintf(dest, (size_t)max, "tar.exe -xf \"%s\" -C \"%s\"",
                archivio, cartella_temp);
    if (n < 0 || n >= max) {
        /* A truncated command is not a missing command: it is a DIFFERENT
         * command, and would extract elsewhere or nothing. */
        dest[0] = '\0';
        return 0;
    }
    return n;
}

int dati_cartella_temp(char *dest, int max, const char *percorso_dati)
{
    const char *sep_win;
    const char *sep_unix;
    const char *sep;
    size_t dir_len;
    int n;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (!percorso_dati || !percorso_dati[0]) {
        return 0;
    }

    /* Last separator, whether '\' or '/': the table in variants.c writes paths
     * with '/' (var_percorsi), the rest of the shell with '\', and this
     * function must recognize both styles instead of breaking on one. No
     * separator means percorso_dati is already in the current folder: dir_len
     * stays 0 and the temp folder is created there, still "next to" in the
     * sense that matters here. */
    sep_win = strrchr(percorso_dati, '\\');
    sep_unix = strrchr(percorso_dati, '/');
    sep = sep_win;
    if (sep_unix && (!sep || sep_unix > sep)) {
        sep = sep_unix;
    }
    dir_len = sep ? (size_t)(sep - percorso_dati) + 1 : 0;

    /* Fixed name: only the variant images live in percorso_dati's folder
     * (system.img, data.img, system-gapps.img, data-gapps.img -- the whole
     * table is in variants.c), so it does not collide with any of them or with
     * the other variant sharing that folder. */
    n = snprintf(dest, (size_t)max, "%.*sHabumiDatiTmp",
                (int)dir_len, percorso_dati);
    if (n < 0 || n >= max) {
        /* Same principle as dati_comando_estrai: a truncated path would
         * extract elsewhere, not act as a missing path. */
        dest[0] = '\0';
        return 0;
    }
    return n;
}

/* Deletes cartella_temp and its only possible content, "data.img".
 *
 * Must be called on EVERY exit of dati_crea_se_manca after creating the
 * folder, success or failure: without it, an attempt failing after extraction
 * (tar.exe exiting with an error mid-copy, MoveFileA failing) would leave up
 * to 4 GiB on disk on every retry. Best effort: if DeleteFileA or
 * RemoveDirectoryA fails (e.g., nothing left to delete) that is not an error
 * that should alter the outcome already decided by the caller. */
static void dati_pulisci_temp(const char *cartella_temp, const char *estratto)
{
    DeleteFileA(estratto);
    RemoveDirectoryA(cartella_temp);
}

/* How many EXTRA retries dati_sposta_con_riprova grants a move after the first
 * attempt before giving up, and how long it waits before each one:
 * EXPONENTIAL, each double the previous. See the comment on
 * dati_sposta_con_riprova in shell.h for the live-product measurement that
 * justifies both the count and the delays. */
#define DATI_SPOSTA_RIPROVE 5
static const DWORD DATI_SPOSTA_ATTESE_MS[DATI_SPOSTA_RIPROVE] = {
    200, 400, 800, 1600, 3200
};

bool dati_sposta_errore_e_transitorio(DWORD errore)
{
    return errore == ERROR_ACCESS_DENIED || errore == ERROR_SHARING_VIOLATION;
}

bool dati_sposta_con_riprova(const char *origine, const char *destinazione,
                             DWORD flag_move, const char *fase,
                             DWORD *ultimo_errore, int *tentativi_fatti)
{
    int tentativo;

    for (tentativo = 1; ; tentativo++) {
        if (MoveFileExA(origine, destinazione, flag_move)) {
            if (tentativo > 1) {
                registro_riga(REG_GUSCIO, "%s: move succeeded on "
                              "attempt %d of %d", fase, tentativo,
                              DATI_SPOSTA_RIPROVE + 1);
            }
            *tentativi_fatti = tentativo;
            return true;
        }
        *ultimo_errore = GetLastError();
        *tentativi_fatti = tentativo;
        if (!dati_sposta_errore_e_transitorio(*ultimo_errore) ||
            tentativo > DATI_SPOSTA_RIPROVE) {
            return false;
        }
        registro_riga(REG_GUSCIO, "%s: move failed on attempt %d "
                      "of %d (%lu), retrying in %lu ms", fase, tentativo,
                      DATI_SPOSTA_RIPROVE + 1, (unsigned long)*ultimo_errore,
                      (unsigned long)DATI_SPOSTA_ATTESE_MS[tentativo - 1]);
        Sleep(DATI_SPOSTA_ATTESE_MS[tentativo - 1]);
    }
}

bool dati_crea_se_manca(const char *archivio, const char *percorso_dati,
                        bool *creato, char *errore, size_t errore_n)
{
    char cartella_temp[MAX_PATH];
    char comando[2 * MAX_PATH + 32];
    char estratto[MAX_PATH];
    DWORD errore_dir;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD esito_processo;

    errore[0] = '\0';
    if (creato) {
        *creato = false;
    }

    /* Common case, and every restart after the first: the file already exists
     * and nothing else is touched. */
    if (GetFileAttributesA(percorso_dati) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }

    /* SearchPathA instead of launching tar.exe blindly: so ABSENCE is distinct
     * from every other failure and can be named explicitly, as the task asks,
     * instead of leaving a CreateProcessA error meaningless to anyone who does
     * not know Win32. */
    if (SearchPathA(NULL, "tar.exe", NULL, 0, NULL, NULL) == 0) {
        snprintf(errore, errore_n,
                "Cannot create /data: tar.exe was not found. "
                "Windows 11 includes it in System32; on a "
                "machine without tar.exe, %s cannot be extracted.", archivio);
        return false;
    }

    /* NEXT TO percorso_dati, not under %TEMP%: see dati_cartella_temp in
     * shell.h for the truncated /data believed good forever that this avoids
     * when the product folder and %TEMP% sit on different volumes. */
    if (!dati_cartella_temp(cartella_temp, sizeof(cartella_temp),
                            percorso_dati)) {
        snprintf(errore, errore_n,
                "The temporary folder path for %s is too "
                "long", percorso_dati);
        return false;
    }

    /* tar.exe -xf does not let you pick the output filename: the archive holds
     * a single file, "data.img", which must be moved onto the variant's path.
     * Built BEFORE creating the folder or launching tar.exe so
     * dati_pulisci_temp always has a valid path to try deleting on every later
     * exit, success or failure. */
    if (snprintf(estratto, sizeof(estratto), "%s\\data.img", cartella_temp)
        >= (int)sizeof(estratto)) {
        snprintf(errore, errore_n,
                "The extracted file path in %s is too long",
                cartella_temp);
        return false;
    }

    /* May already exist from a prior failed attempt (or from the best-effort
     * cleanup below): ERROR_ALREADY_EXISTS is fine, tar.exe overwrites what is
     * inside. Any other error (permissions, invalid path) must be named HERE:
     * without this distinction the failure surfaces only later from a tar.exe
     * that cannot find the folder and returns a generic exit code -- the log
     * would talk about an "exit code" instead of the truth, "cannot create
     * temporary folder". */
    if (!CreateDirectoryA(cartella_temp, NULL)) {
        errore_dir = GetLastError();
        if (errore_dir != ERROR_ALREADY_EXISTS) {
            snprintf(errore, errore_n,
                    "Cannot create temporary folder %s (%lu)",
                    cartella_temp, errore_dir);
            return false;
        }
    }

    if (!dati_comando_estrai(comando, sizeof(comando), archivio,
                             cartella_temp)) {
        snprintf(errore, errore_n,
                "The extraction command for %s does not fit in the buffer",
                archivio);
        dati_pulisci_temp(cartella_temp, estratto);
        return false;
    }

    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    /* CREATE_NO_WINDOW: the shell is -mwindows with no console of its own, and
     * without this flag tar.exe would flash one open and closed. */
    if (!CreateProcessA(NULL, comando, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        snprintf(errore, errore_n,
                "Cannot start tar.exe to extract %s (%lu)",
                archivio, GetLastError());
        dati_pulisci_temp(cartella_temp, estratto);
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    esito_processo = 0;
    GetExitCodeProcess(pi.hProcess, &esito_processo);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (esito_processo != 0) {
        snprintf(errore, errore_n,
                "tar.exe exited with code %lu while extracting %s",
                esito_processo, archivio);
        dati_pulisci_temp(cartella_temp, estratto);
        return false;
    }

    {
        /* dati_sposta_con_riprova instead of a bare MoveFileA: same risk of
         * transient sharing conflict (antivirus, indexer) as moving the system
         * image in variante_estrai_immagine (main.c), with the same retry
         * schedule -- here the file is the 4 GiB /data instead of the
         * 1.6-2.6 GB image, but the live-product failure (see the comment on
         * dati_sposta_con_riprova in shell.h) does not depend on which file
         * hits it. flag_move is 0, not MOVEFILE_REPLACE_EXISTING:
         * percorso_dati must not exist yet by construction (this function
         * already returned at the top if GetFileAttributesA found it). */
        DWORD ultimo_errore = 0;
        int tentativi = 0;

        if (!dati_sposta_con_riprova(estratto, percorso_dati, 0, "/data",
                                     &ultimo_errore, &tentativi)) {
            snprintf(errore, errore_n,
                    "Extracted %s but cannot move it to %s after %d "
                    "attempts (%lu)", estratto, percorso_dati, tentativi,
                    (unsigned long)ultimo_errore);
            dati_pulisci_temp(cartella_temp, estratto);
            return false;
        }
    }
    /* Same volume by construction (dati_cartella_temp): this move is ALWAYS an
     * atomic filesystem rename, never a cross-volume copy-then-delete that
     * could leave a truncated data.img on a mid-copy shutdown. estratto no
     * longer exists (it was moved): dati_pulisci_temp tries it anyway, fails
     * silently on it, and removes only the now-empty folder. */
    dati_pulisci_temp(cartella_temp, estratto);

    if (creato) {
        *creato = true;
    }
    return true;
}
