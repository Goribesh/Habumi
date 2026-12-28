/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-apk.c -- the testable parts of drag-and-drop installation.
 *
 * Actually installing requires a running VM and an APK: that is verified by
 * testing on the live product. Here we test the three decisions that can go
 * wrong silently: whether a file is an APK, which command is built, and which
 * line of adb output is shown to the user. */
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

static void riconosce_un_apk(void)
{
    CHECK(apk_e_apk("gioco.apk"));
    /* Windows file names are case-insensitive: GIOCO.APK is an APK. */
    CHECK(apk_e_apk("GIOCO.APK"));
    CHECK(apk_e_apk("Gioco.Apk"));
    CHECK(apk_e_apk("C:\\cartella con spazi\\app.apk"));
}

static void rifiuta_cio_che_non_lo_e(void)
{
    /* The tricky case: the right extension in the middle, not at the end. */
    CHECK(!apk_e_apk("gioco.apk.txt"));
    CHECK(!apk_e_apk("apk"));
    CHECK(!apk_e_apk("gioco.zip"));
    /* Extension without a name: not a file to install. */
    CHECK(!apk_e_apk(".apk"));
    CHECK(!apk_e_apk(""));
    CHECK(!apk_e_apk(NULL));
}

static void costruisce_il_comando_di_installazione(void)
{
    char cmd[256];

    CHECK(apk_comando(cmd, sizeof(cmd), "C:\\cartella con spazi\\app.apk") > 0);
    /* -r reinstalls while preserving data: what you need when rebuilding the
     * same app twenty times. The quotes handle spaces. */
    CHECK(strcmp(cmd, "install -r \"C:\\cartella con spazi\\app.apk\"") == 0);
}

static void un_comando_troncato_non_si_costruisce(void)
{
    char corto[16];

    CHECK(apk_comando(corto, sizeof(corto), "C:\\percorso lungo\\app.apk") == 0);
    CHECK(corto[0] == '\0');
    CHECK(apk_comando(NULL, 16, "a.apk") == 0);
    CHECK(apk_comando(corto, sizeof(corto), NULL) == 0);
}

/* The tests for the last line of adb output were MOVED to test-adb.c together
 * with the function: they parse how adb writes, not what an APK is. */

int main(void)
{
    riconosce_un_apk();
    rifiuta_cio_che_non_lo_e();
    costruisce_il_comando_di_installazione();
    un_comando_troncato_non_si_costruisce();

    printf("test-apk: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
