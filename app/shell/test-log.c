/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-log.c -- compiles standalone, without Win32 or QEMU.
 *
 * Counter instead of assert(): with assert() the first failure aborts the
 * program and you do not learn which other cases would have passed. Same
 * pattern as qemu/ui-winq/test-winq-coord.c. */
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

static void una_riga_esce_col_suo_prefisso(void)
{
    char buf[512];
    int n;

    registro_apri();
    registro_riga(REG_GUSCIO, "ciao %d", 42);
    n = registro_nuove(buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(strstr(buf, "[shell]") != NULL);
    CHECK(strstr(buf, "ciao 42") != NULL);
    CHECK(strstr(buf, "\r\n") != NULL);
    registro_chiudi();
}

static void le_tre_sorgenti_hanno_tre_prefissi(void)
{
    char buf[512];

    registro_apri();
    registro_riga(REG_GUSCIO, "a");
    registro_riga(REG_QEMU, "b");
    registro_riga(REG_GUEST, "c");
    registro_nuove(buf, sizeof(buf));
    CHECK(strstr(buf, "[shell]") != NULL);
    CHECK(strstr(buf, "[qemu]") != NULL);
    CHECK(strstr(buf, "[guest]") != NULL);
    registro_chiudi();
}

static void cio_che_e_stato_consegnato_non_torna(void)
{
    char buf[512];

    registro_apri();
    registro_riga(REG_GUSCIO, "prima");
    CHECK(registro_nuove(buf, sizeof(buf)) > 0);
    /* Without new lines the second read must return zero: the window calls
     * this function on a timer, and if it returned everything each time the
     * panel would grow forever with duplicates. */
    CHECK(registro_nuove(buf, sizeof(buf)) == 0);
    registro_riga(REG_GUSCIO, "dopo");
    CHECK(registro_nuove(buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "dopo") != NULL);
    CHECK(strstr(buf, "prima") == NULL);
    registro_chiudi();
}

static void il_registro_non_sfonda_col_troppo(void)
{
    char buf[256];
    int i, n;

    registro_apri();
    for (i = 0; i < 5000; i++) {
        registro_riga(REG_QEMU, "riga numero %d con un po' di testo per fare volume", i);
    }
    /* A small buffer must return what fits, without writing out of bounds,
     * without losing the terminator, and without consuming what does not fit. */
    n = registro_nuove(buf, sizeof(buf));
    CHECK(n > 0);                      /* at least one line fits */
    CHECK(n < (int)sizeof(buf));
    CHECK(buf[n] == '\0');
    /* Lines that did NOT fit must not be consumed: without this line, a
     * registro_nuove that discards what it cannot copy would pass the test
     * while silently dropping lines. */
    CHECK(registro_nuove(buf, sizeof(buf)) > 0);
    registro_chiudi();
}

/* REG_LUNGHEZZA is 256 in log.c, but it is private there and not visible here:
 * use a nearby local constant so the line fills almost the entire ring line
 * slot (including prefix) without depending on a module internal detail. */
#define RIGA_LUNGA_TESTO 240

static void una_riga_piu_grande_del_buffer_non_blocca(void)
{
    char lunga[RIGA_LUNGA_TESTO + 1];
    char area[65];   /* 64 for the call, +1 sentinel byte past max */
    char *buf = area;
    int i, n;

    registro_apri();
    for (i = 0; i < RIGA_LUNGA_TESTO; i++) {
        lunga[i] = 'x';
    }
    lunga[RIGA_LUNGA_TESTO] = '\0';
    registro_riga(REG_GUSCIO, "%s", lunga);

    area[64] = (char)0xAA;
    n = registro_nuove(buf, 64);
    /* Progress check: without advancing, this and subsequent calls would hit
     * the same line and condition forever -- a silent stall, not a delay. */
    CHECK(n > 0);
    CHECK(n < 64);
    CHECK(buf[n] == '\0');
    CHECK(area[64] == (char)0xAA);           /* nothing written past max */
    /* Truncation must be visible: a silently truncated line is another lie. */
    CHECK(n >= 3 && strcmp(buf + n - 3, "...") == 0);

    /* The long line must be CONSUMED even if truncated: a second call must
     * return the next line, not repeat the truncated one. */
    registro_riga(REG_GUSCIO, "dopo la riga lunga");
    n = registro_nuove(buf, 64);
    CHECK(n > 0);
    CHECK(strstr(buf, "dopo la riga lunga") != NULL);
    CHECK(strstr(buf, "xxxx") == NULL);
    registro_chiudi();
}

/* THE FILE IS FOR WHEN THE PROCESS DIES, and this test exists for a measured
 * reason: QEMU died during a Venus test, and the reason was in its stderr --
 * which the shell collects in the log, i.e. in a panel that closed along with
 * the process. The information had been captured and lost.
 *
 * Verify that the line is in the file IMMEDIATELY, not at session end: without
 * flushing every line, a crash drops the very last lines -- the ones that say
 * why. */
static void ogni_riga_finisce_anche_nel_file_subito(void)
{
    char buf[512];
    FILE *f;
    long dimensione;

    remove("prova-registro.log");
    /* This env var exists so we can test this without writing to the real
     * product path, and as an escape hatch for anyone wanting the log
     * elsewhere. */
    _putenv("GUSCIO_REGISTRO_FILE=prova-registro.log");
    registro_apri();
    registro_riga(REG_QEMU, "morto per la ragione %d", 42);

    /* While the log is STILL OPEN: the crash case. */
    f = fopen("prova-registro.log", "rb");
    CHECK(f != NULL);
    if (f) {
        size_t letti = fread(buf, 1, sizeof(buf) - 1, f);
        buf[letti] = '\0';
        fclose(f);
        CHECK(strstr(buf, "[qemu]") != NULL);
        CHECK(strstr(buf, "morto per la ragione 42") != NULL);
    }

    registro_chiudi();
    f = fopen("prova-registro.log", "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        dimensione = ftell(f);
        fclose(f);
        CHECK(dimensione > 0);
    }
    remove("prova-registro.log");
    _putenv("GUSCIO_REGISTRO_FILE=");
}

/* An impossible path must NOT break the log: logging is a helper, and a
 * helper that prevents the product from starting is worse than having none. */
static void un_file_che_non_si_apre_non_ferma_il_registro(void)
{
    char buf[256];

    _putenv("GUSCIO_REGISTRO_FILE=cartella-che-non-esiste/e/nemmeno/questa.log");
    registro_apri();
    registro_riga(REG_GUSCIO, "il registro funziona comunque");
    CHECK(registro_nuove(buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "il registro funziona comunque") != NULL);
    registro_chiudi();
    _putenv("GUSCIO_REGISTRO_FILE=");
}

int main(void)
{
    una_riga_esce_col_suo_prefisso();
    le_tre_sorgenti_hanno_tre_prefissi();
    cio_che_e_stato_consegnato_non_torna();
    il_registro_non_sfonda_col_troppo();
    una_riga_piu_grande_del_buffer_non_blocca();
    ogni_riga_finisce_anche_nel_file_subito();
    un_file_che_non_si_apre_non_ferma_il_registro();

    printf("test-registro: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
