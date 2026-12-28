/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-file.c -- decisions for copying a file into the guest.
 *
 * Actually copying requires a running VM: that is verified by testing on the
 * live product. Here we test the two things that fail silently: which names
 * the ANSI channel can carry, and which command is built. */
#include <stdio.h>
#include <string.h>
#include <windows.h>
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

static void trasporta_i_nomi_che_l_ansi_rappresenta(void)
{
    CHECK(file_nome_trasportabile(L"canzone.mp3"));
    CHECK(file_nome_trasportabile(L"con spazi e (parentesi).pdf"));
    /* Accented characters pass on code page 1252, and that is the case that
     * matters: in Italian an accented filename is the norm, not an edge case. */
    CHECK(file_nome_trasportabile(L"citt\u00e0.txt"));
    CHECK(file_nome_trasportabile(L"perch\u00e9 no.txt"));
}

static void rifiuta_i_nomi_che_perderebbe(void)
{
    /* Cyrillic: outside 1252. Without this check the file would arrive in the
     * guest with a DIFFERENT name than what the user sees, which is worse than
     * not arriving -- no error, and a file you cannot find again. */
    CHECK(!file_nome_trasportabile(L"\u043f\u0435\u0441\u043d\u044f.mp3"));
    /* Chinese, and an emoji: same reason. */
    CHECK(!file_nome_trasportabile(L"\u6b4c.mp3"));
    CHECK(!file_nome_trasportabile(L"\U0001F3B5.mp3"));
    CHECK(!file_nome_trasportabile(NULL));
}

static void costruisce_il_comando_di_copia(void)
{
    char cmd[512];

    CHECK(file_comando_push(cmd, sizeof(cmd), "C:\\musica\\canzone.mp3") > 0);
    CHECK(strcmp(cmd, "push \"C:\\musica\\canzone.mp3\" "
                      "\"/sdcard/Download/\"") == 0);
    /* The host path must be quoted or a space splits it into two arguments
     * and adb tries to copy a nonexistent file. */
    CHECK(file_comando_push(cmd, sizeof(cmd), "C:\\con spazi\\a.txt") > 0);
    CHECK(strstr(cmd, "\"C:\\con spazi\\a.txt\"") != NULL);
}

static void il_bersaglio_finisce_sempre_con_la_barra(void)
{
    char cmd[512];

    /* NEGATIVE TEST, and the one that matters: without the trailing slash adb
     * creates a FILE named Download when the folder does not exist, and the
     * file "arrives" under a name no app will find. Any future flattening of
     * the target must fail this test. */
    CHECK(file_comando_push(cmd, sizeof(cmd), "C:\\a\\b.mp3") > 0);
    CHECK(strstr(cmd, "/sdcard/Download/") != NULL);
    CHECK(strstr(cmd, "/sdcard/Downloadb.mp3") == NULL);
    CHECK(strstr(cmd, "/sdcard/Download\"") == NULL);
}

static void un_comando_troncato_non_si_costruisce(void)
{
    char cmd[16];

    /* A truncated command is not a missing command: it is a DIFFERENT command,
     * and it would copy elsewhere or nothing at all. */
    CHECK(file_comando_push(cmd, sizeof(cmd), "C:\\molto\\lungo\\davvero.mp3")
          == 0);
    CHECK(cmd[0] == '\0');
    CHECK(file_comando_push(NULL, 10, "C:\\a.mp3") == 0);
    CHECK(file_comando_push(cmd, 0, "C:\\a.mp3") == 0);
    CHECK(file_comando_push(cmd, sizeof(cmd), NULL) == 0);
    CHECK(file_comando_push(cmd, sizeof(cmd), "") == 0);
}

int main(void)
{
    /* The accented-name tests ASSUME this machine uses code page 1252:
     * printing it makes the assumption visible instead of leaving a baffling
     * failure for anyone running on a different machine. */
    printf("test-file: tabella ANSI di questa macchina = %u\n",
           (unsigned)GetACP());
    trasporta_i_nomi_che_l_ansi_rappresenta();
    rifiuta_i_nomi_che_perderebbe();
    costruisce_il_comando_di_copia();
    il_bersaglio_finisce_sempre_con_la_barra();
    un_comando_troncato_non_si_costruisce();

    printf("test-file: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
