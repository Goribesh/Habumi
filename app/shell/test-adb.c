/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-adb.c -- tests for adb command-line construction.
 *
 * PURE part only: actually running adb would require a running VM, which is
 * verified by testing on the live product. Here we guard what can break
 * silently, i.e. a wrong or truncated command line. */
#include <stdio.h>
#include <stdlib.h>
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

static void la_riga_ha_le_virgolette_e_la_porta(void)
{
    char riga[256];

    CHECK(adb_riga(riga, sizeof(riga), "C:\\con spazi\\adb.exe", 15555,
                   "install -r \"C:\\app.apk\"") > 0);
    /* Quotes around the adb path are required: it lives in a folder with
     * spaces (Desktop\AndroidRuntimeARM64\runtime\bin), and without quotes the
     * command would split at the first space. */
    CHECK(strstr(riga, "\"C:\\con spazi\\adb.exe\"") == riga);
    CHECK(strstr(riga, "-s 127.0.0.1:15555") != NULL);
    CHECK(strstr(riga, "install -r \"C:\\app.apk\"") != NULL);
    /* No "shell" added: that is the point of the raw variant. */
    CHECK(strstr(riga, "shell") == NULL);
}

static void una_riga_troncata_non_si_esegue(void)
{
    char corto[20];

    /* A truncated line is not a missing command: it is a DIFFERENT command,
     * and running it would be worse than not running it. */
    CHECK(adb_riga(corto, sizeof(corto), "C:\\adb.exe", 15555,
                   "install -r \"C:\\un percorso molto lungo\\app.apk\"") == 0);
    CHECK(corto[0] == '\0');
}

static void gli_argomenti_nulli_non_fanno_danno(void)
{
    char riga[64];

    CHECK(adb_riga(NULL, 64, "adb", 1, "x") == 0);
    CHECK(adb_riga(riga, 0, "adb", 1, "x") == 0);
    CHECK(adb_riga(riga, sizeof(riga), NULL, 1, "x") == 0);
    CHECK(adb_riga(riga, sizeof(riga), "adb", 1, NULL) == 0);
}

/* The two tests below were MOVED from test-apk.c without changing a single
 * CHECK: they read the last line of adb output, which is not APK-specific --
 * the same logic is needed for copying a file. */
static void prende_l_ultima_riga_non_vuota(void)
{
    char riga[128];

    /* That is where adb puts Success or Failure. Everything else is noise. */
    CHECK(adb_ultima_riga("Performing Streamed Install\nSuccess\n",
                          riga, sizeof(riga)) > 0);
    CHECK(strcmp(riga, "Success") == 0);

    /* Trailing blank lines must not win over the real message. */
    CHECK(adb_ultima_riga("Failure [INSTALL_FAILED_ALREADY_EXISTS]\n\n\n",
                          riga, sizeof(riga)) > 0);
    CHECK(strcmp(riga, "Failure [INSTALL_FAILED_ALREADY_EXISTS]") == 0);

    /* adb on Windows terminates lines with \r\n: \r must not end up in the
     * log, where it would print a carriage return mid-line. */
    CHECK(adb_ultima_riga("Success\r\n", riga, sizeof(riga)) > 0);
    CHECK(strcmp(riga, "Success") == 0);

    /* Output without a trailing newline: happens when the process dies. */
    CHECK(adb_ultima_riga("Success", riga, sizeof(riga)) > 0);
    CHECK(strcmp(riga, "Success") == 0);
}

static void un_uscita_vuota_non_inventa_niente(void)
{
    char riga[128];

    CHECK(adb_ultima_riga("", riga, sizeof(riga)) == 0);
    CHECK(riga[0] == '\0');
    CHECK(adb_ultima_riga("\n\n", riga, sizeof(riga)) == 0);
    CHECK(adb_ultima_riga(NULL, riga, sizeof(riga)) == 0);
    CHECK(adb_ultima_riga("Success", NULL, 10) == 0);
}

static void la_scadenza_cresce_con_i_byte(void)
{
    /* Zero and zero: the base remains. Process startup, handshake with the adb
     * server, and the reply all cost time regardless of workload. */
    CHECK(adb_scadenza_trasferimento(0, 0) == 20000);
    /* 10 MB in one file: one second for the bytes, 40 ms for the file. */
    CHECK(adb_scadenza_trasferimento(10485760, 1) == 21040);
    /* 100 MB: ten extra seconds. MEASURED: 200 MB real takes 3.5 s, so the
     * margin here is fivefold. */
    CHECK(adb_scadenza_trasferimento(104857600, 1) == 30040);
    /* 1 GiB: 102.4 s granted plus the base. */
    CHECK(adb_scadenza_trasferimento(1073741824LL, 1) == 122440);
    /* Negative sizes do not exist and must not become an infinite timeout: the
     * return type is unsigned, so underflow would wrap around. */
    CHECK(adb_scadenza_trasferimento(-1, -1) == 20000);
    /* An absurd count is CAPPED at one hour. The cap handles bogus sizes, not
     * large files: the guest holds 4 GB, which at the floor takes seven
     * minutes. */
    CHECK(adb_scadenza_trasferimento(1000000000000LL, 1) == 3600000);
}

static void la_scadenza_conta_anche_i_FILE(void)
{
    /* THE CASE THAT BYTES ALONE GOT WRONG, found by measurement: a folder of
     * small files costs ~6.9 ms per file and nearly zero bytes. By bytes alone
     * this folder would have gotten 20 s against the ~14 s it needs, a margin
     * that breaks on the first slower machine. */
    CHECK(adb_scadenza_trasferimento(50000, 500) == 20004 + 20000);
    /* At the tree cap: 2000 files grant 80 s beyond the base, against the
     * ~14 s measured for two thousand. */
    CHECK(adb_scadenza_trasferimento(0, 2000) == 100000);
    /* A single zero-byte file is not zero work: base plus its per-file cost. */
    CHECK(adb_scadenza_trasferimento(0, 1) == 20040);
}

/* --- product root: guscio_radice_calcola and guscio_radice_verifica
 *
 * Blocker 3 from the final review, measured on double-click: cwd =
 * runtime\bin\ (where Explorer puts it), zero processes, no window, no log.
 * These two functions are the PURE part of the fix -- no GetModuleFileNameA,
 * no SetCurrentDirectoryA -- so they can be tested without a real executable
 * to move around. The impure orchestration (guscio_radice_imposta) remains
 * untested here, like guscio_percorso_accanto above: it is exercised by the
 * three manual VM tests required by the task. */

static void la_radice_e_due_livelli_sopra_la_cartella_dell_eseguibile(void)
{
    char radice[MAX_PATH];

    /* The real case: the release package ships
     * <root>\runtime\bin\Habumi.exe. */
    CHECK(guscio_radice_calcola(
        "C:\\Users\\pippo\\Desktop\\AndroidRuntimeARM64\\runtime\\bin\\"
        "Habumi.exe", radice, sizeof(radice)));
    CHECK(strcmp(radice,
                 "C:\\Users\\pippo\\Desktop\\AndroidRuntimeARM64") == 0);

    /* A single-level root remains a clean cut. */
    CHECK(guscio_radice_calcola("C:\\runtime\\bin\\Habumi.exe",
                                radice, sizeof(radice)));
    CHECK(strcmp(radice, "C:") == 0);
}

static void un_eseguibile_senza_tre_barre_non_ha_radice(void)
{
    char radice[MAX_PATH];

    /* Fewer than three backslashes: there is no <root>\runtime\bin\ layout
     * to walk up from. This would only happen with a degenerate path from
     * GetModuleFileNameA -- and in that case there is nothing to compute, not
     * just nothing to verify afterward. */
    CHECK(!guscio_radice_calcola("Habumi.exe", radice,
                                 sizeof(radice)));
    CHECK(!guscio_radice_calcola("bin\\Habumi.exe", radice,
                                 sizeof(radice)));
    CHECK(!guscio_radice_calcola("runtime\\bin\\Habumi.exe", radice,
                                 sizeof(radice)));
}

static void gli_argomenti_nulli_alla_radice_non_fanno_danno(void)
{
    char radice[MAX_PATH];

    CHECK(!guscio_radice_calcola(NULL, radice, sizeof(radice)));
    CHECK(!guscio_radice_calcola("C:\\a\\b\\c.exe", NULL, sizeof(radice)));
    CHECK(!guscio_radice_calcola("C:\\a\\b\\c.exe", radice, 0));
}

/* Real temporary directory for guscio_radice_verifica tests: verification
 * touches disk (GetFileAttributesA), so a fake string is not enough here.
 * Copy of percorso_temporaneo/togli_albero from test-drop.c, in ANSI rather
 * than wide: two tests do not justify sharing the helper across test files. */
static void percorso_temporaneo_prova(char *dove, int max, const char *nome)
{
    const char *tmp = getenv("TEMP");
    int n;

    if (!tmp || !tmp[0]) {
        tmp = "C:\\Windows\\Temp";
    }
    n = snprintf(dove, (size_t)max, "%s\\%s", tmp, nome);
    if (n < 0 || n >= max) {
        dove[0] = '\0';
    }
}

static void togli_albero_prova(const char *radice)
{
    char cmd[MAX_PATH + 64];
    int n;

    /* Short-path guard: without it, an "rd /s /q" with an empty or near-empty
     * root would hit a directory that is not our temporary one. */
    if (!radice || !radice[0] || strlen(radice) < 8) {
        return;
    }
    n = snprintf(cmd, sizeof(cmd), "cmd /c rd /s /q \"%s\" 2>nul", radice);
    if (n < 0 || (size_t)n >= sizeof(cmd)) {
        return;
    }
    system(cmd);
}

static void la_verifica_trova_configurazione_sotto_runtime_bin(void)
{
    char radice[MAX_PATH];
    char cartella[MAX_PATH];
    char atteso[MAX_PATH];
    char provato[MAX_PATH];
    FILE *f;

    percorso_temporaneo_prova(radice, sizeof(radice), "pf-radice-ok");
    togli_albero_prova(radice);
    CreateDirectoryA(radice, NULL);
    snprintf(cartella, sizeof(cartella), "%s\\runtime", radice);
    CreateDirectoryA(cartella, NULL);
    snprintf(cartella, sizeof(cartella), "%s\\runtime\\bin", radice);
    CreateDirectoryA(cartella, NULL);
    snprintf(atteso, sizeof(atteso), "%s\\runtime\\bin\\config.txt",
             radice);
    f = fopen(atteso, "w");
    CHECK(f != NULL);
    if (f) {
        fclose(f);
    }

    CHECK(guscio_radice_verifica(radice, provato, sizeof(provato)));
    CHECK(strcmp(provato, atteso) == 0);

    togli_albero_prova(radice);
}

static void la_verifica_fallisce_e_nomina_cosa_cercava(void)
{
    char radice[MAX_PATH];
    char provato[MAX_PATH];

    /* Valid root folder, but without runtime\bin\config.txt inside: this is
     * exactly a broken package or wrong folder -- the case that currently
     * exits silently. */
    percorso_temporaneo_prova(radice, sizeof(radice), "pf-radice-vuota");
    togli_albero_prova(radice);
    CreateDirectoryA(radice, NULL);

    CHECK(!guscio_radice_verifica(radice, provato, sizeof(provato)));
    /* The message must name what it looked for: that is the whole point of
     * the fix, measured today as "the product exits SILENTLY". */
    CHECK(strstr(provato, "runtime\\bin\\config.txt") != NULL);

    togli_albero_prova(radice);
}

int main(void)
{
    la_riga_ha_le_virgolette_e_la_porta();
    una_riga_troncata_non_si_esegue();
    gli_argomenti_nulli_non_fanno_danno();
    prende_l_ultima_riga_non_vuota();
    un_uscita_vuota_non_inventa_niente();
    la_scadenza_cresce_con_i_byte();
    la_scadenza_conta_anche_i_FILE();
    la_radice_e_due_livelli_sopra_la_cartella_dell_eseguibile();
    un_eseguibile_senza_tre_barre_non_ha_radice();
    gli_argomenti_nulli_alla_radice_non_fanno_danno();
    la_verifica_trova_configurazione_sotto_runtime_bin();
    la_verifica_fallisce_e_nomina_cosa_cercava();

    printf("test-adb: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
