/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-data.c -- the testable part of /data creation.
 *
 * Actually extracting requires tar.exe, a real archive, and disk: that is
 * verified manually (see the task report). Here we test what fails silently
 * without touching anything: which command is built, where the temporary
 * directory is created, and which failed-move errors are worth retrying. */
#include <stdio.h>
#include <string.h>
#include "shell.h"

static int totali = 0;
static int fallimenti = 0;

#define CHECK(expr) do { \
    totali++; \
    if (!(expr)) { \
        fallimenti++; \
        printf("FALLITO %s:%d  %s\n", __FILE__, __LINE__, #expr); \
    } \
} while (0)

static void costruisce_il_comando_di_estrazione(void)
{
    char cmd[512];

    CHECK(dati_comando_estrai(cmd, sizeof(cmd), "runtime\\empty-data.zip",
                              "C:\\Temp\\HabumiDati") > 0);
    CHECK(strcmp(cmd, "tar.exe -xf \"runtime\\empty-data.zip\" -C "
                      "\"C:\\Temp\\HabumiDati\"") == 0);
}

static void le_virgolette_proteggono_gli_spazi(void)
{
    char cmd[512];

    /* Both the archive and the temporary directory (inside AppData) can
     * contain spaces in their paths: without quotes the space would split the
     * line into separate arguments and tar.exe would look for a nonexistent
     * file. */
    CHECK(dati_comando_estrai(cmd, sizeof(cmd), "C:\\con spazi\\dati.zip",
                              "C:\\Users\\nome cognome\\Temp") > 0);
    CHECK(strstr(cmd, "\"C:\\con spazi\\dati.zip\"") != NULL);
    CHECK(strstr(cmd, "\"C:\\Users\\nome cognome\\Temp\"") != NULL);
}

static void un_comando_troncato_non_si_costruisce(void)
{
    char corto[16];

    /* A truncated command is not a missing command: it is a DIFFERENT command,
     * and it would extract elsewhere or nowhere. */
    CHECK(dati_comando_estrai(corto, sizeof(corto), "runtime\\empty-data.zip",
                              "C:\\Temp\\HabumiDati") == 0);
    CHECK(corto[0] == '\0');
    CHECK(dati_comando_estrai(NULL, 16, "a.zip", "C:\\t") == 0);
    CHECK(dati_comando_estrai(corto, 0, "a.zip", "C:\\t") == 0);
    CHECK(dati_comando_estrai(corto, sizeof(corto), NULL, "C:\\t") == 0);
    CHECK(dati_comando_estrai(corto, sizeof(corto), "", "C:\\t") == 0);
    CHECK(dati_comando_estrai(corto, sizeof(corto), "a.zip", NULL) == 0);
    CHECK(dati_comando_estrai(corto, sizeof(corto), "a.zip", "") == 0);
}

/* The temporary directory is created ON THE SAME VOLUME as the destination: if
 * MoveFileA had to cross two different volumes it would fall back to a 4 GiB
 * copy instead of a rename, and a mid-way crash would leave a truncated
 * data.img believed good forever (see the comment on dati_cartella_temp in
 * shell.h). Here we verify that the directory prefix matches percorso_dati by
 * construction, both with '\' and '/', and that the chosen name does not
 * collide with any of the files that actually live in that directory (the
 * variant table, see variants.c). */
static void la_cartella_temp_sta_sullo_stesso_volume(void)
{
    char cmd[MAX_PATH];

    CHECK(dati_cartella_temp(cmd, sizeof(cmd),
                             "C:\\Prodotto\\guest\\images\\android\\data.img")
          > 0);
    CHECK(strcmp(cmd, "C:\\Prodotto\\guest\\images\\android\\"
                      "HabumiDatiTmp") == 0);

    /* var_percorsi (variants.c) writes its paths with '/', not '\': the same
     * directory must come out with that style as well. */
    CHECK(dati_cartella_temp(cmd, sizeof(cmd),
                             "guest/images/android/data.img") > 0);
    CHECK(strcmp(cmd, "guest/images/android/HabumiDatiTmp") == 0);
    /* Must not collide with any of the four files in the variants.c table, or
     * with the destination itself. */
    CHECK(strcmp(cmd, "guest/images/android/data.img") != 0);
    CHECK(strcmp(cmd, "guest/images/android/data-gapps.img") != 0);
    CHECK(strcmp(cmd, "guest/images/android/system.img") != 0);
    CHECK(strcmp(cmd, "guest/images/android/system-gapps.img") != 0);

    /* No separator: percorso_dati is already in the current directory. */
    CHECK(dati_cartella_temp(cmd, sizeof(cmd), "data.img") > 0);
    CHECK(strcmp(cmd, "HabumiDatiTmp") == 0);

    /* A truncated path is a DIFFERENT path, not a missing path: same principle
     * as dati_comando_estrai. */
    {
        char corto[8];

        CHECK(dati_cartella_temp(corto, sizeof(corto),
                                 "guest/images/android/data.img") == 0);
        CHECK(corto[0] == '\0');
    }
    CHECK(dati_cartella_temp(NULL, sizeof(cmd), "data.img") == 0);
    CHECK(dati_cartella_temp(cmd, 0, "data.img") == 0);
    CHECK(dati_cartella_temp(cmd, sizeof(cmd), NULL) == 0);
    CHECK(dati_cartella_temp(cmd, sizeof(cmd), "") == 0);
}

/* Only the two errors measured as TRANSIENT (see the live-product comment in
 * shell.h above dati_sposta_con_riprova) trigger a move retry: every other
 * Win32 error does not improve by waiting, and retrying it would waste up to
 * six seconds on a permanent failure. This is the only decision in the retry
 * scheme that can go wrong silently without a test: the rest (real
 * MoveFileExA, real Sleep) is verified manually. */
static void solo_i_due_errori_transitori_fanno_riprovare(void)
{
    CHECK(dati_sposta_errore_e_transitorio(ERROR_ACCESS_DENIED));
    CHECK(dati_sposta_errore_e_transitorio(ERROR_SHARING_VIOLATION));
    CHECK(!dati_sposta_errore_e_transitorio(ERROR_FILE_NOT_FOUND));
    CHECK(!dati_sposta_errore_e_transitorio(ERROR_ALREADY_EXISTS));
    CHECK(!dati_sposta_errore_e_transitorio(ERROR_DISK_FULL));
    CHECK(!dati_sposta_errore_e_transitorio(0));
}

int main(void)
{
    costruisce_il_comando_di_estrazione();
    le_virgolette_proteggono_gli_spazi();
    un_comando_troncato_non_si_costruisce();
    la_cartella_temp_sta_sullo_stesso_volume();
    solo_i_due_errori_transitori_fanno_riprovare();

    printf("test-dati: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
