/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-archive.c -- keeping evidence from the previous run.
 *
 * WHY THIS MODULE EXISTS: the guest serial log is cleared on every startup
 * (vm.c) and the shell log is reopened with "w" (log.c), for two GOOD
 * reasons -- not reading a boot_completed from two hours ago, and not
 * mistaking a message from the second-to-last launch as new. Together, though,
 * they make it impossible to investigate a failure that occurs once every few
 * hours: the trace of system_server dying survived only because it was read by
 * hand before the next restart. Here the previous file is moved instead of
 * destroyed, and the ACTIVE file stays clean as before.
 *
 * These tests touch the REAL filesystem under Windows temp: rotation is built
 * from MoveFile and DeleteFile, and testing it with fakes would test the
 * fakes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <wchar.h>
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

/* A fixed timestamp, not now: the archive name is a decision and is tested
 * against a known value, otherwise the test output would change every second. */
static SYSTEMTIME ora_finta(WORD anno, WORD mese, WORD giorno, WORD h, WORD m,
                            WORD s)
{
    SYSTEMTIME t;

    memset(&t, 0, sizeof(t));
    t.wYear = anno;
    t.wMonth = mese;
    t.wDay = giorno;
    t.wHour = h;
    t.wMinute = m;
    t.wSecond = s;
    return t;
}

static void cartella_di_prova(char *dove, int max, const char *nome)
{
    const char *tmp = getenv("TEMP");

    if (!tmp || !tmp[0]) {
        tmp = "C:\\Windows\\Temp";
    }
    snprintf(dove, (size_t)max, "%s\\%s", tmp, nome);
}

static void scrivi(const char *percorso, const char *testo)
{
    FILE *f = fopen(percorso, "wb");

    if (f) {
        fputs(testo, f);
        fclose(f);
    }
}

static bool esiste(const char *percorso)
{
    return GetFileAttributesA(percorso) != INVALID_FILE_ATTRIBUTES;
}

static int quanti_file(const char *cartella)
{
    char modello[MAX_PATH];
    WIN32_FIND_DATAA t;
    HANDLE h;
    int n = 0;

    snprintf(modello, sizeof(modello), "%s\\*.log", cartella);
    h = FindFirstFileA(modello, &t);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    do {
        n++;
    } while (FindNextFileA(h, &t));
    FindClose(h);
    return n;
}

static void togli_cartella(const char *cartella)
{
    char cmd[MAX_PATH + 64];

    /* Short-path guard: an "rd /s /q" with an empty root would hit the drive
     * root. */
    if (!cartella || strlen(cartella) < 8) {
        printf("test-archivio: RIFIUTO di cancellare '%s'\n",
               cartella ? cartella : "(nullo)");
        return;
    }
    snprintf(cmd, sizeof(cmd), "cmd /c rd /s /q \"%s\" 2>nul", cartella);
    system(cmd);
}

static void il_nome_porta_la_data_ordinabile(void)
{
    char nome[MAX_PATH];
    SYSTEMTIME t = ora_finta(2026, 8, 4, 14, 30, 59);

    CHECK(archivio_nome(nome, sizeof(nome), "C:\\log\\archivio", "seriale", &t)
          > 0);
    /* YEAR-MONTH-DAY then time: so alphabetical order IS chronological order,
     * and pruning the oldest becomes "delete the first ones". */
    CHECK(strcmp(nome, "C:\\log\\archivio\\seriale-20260804-143059.log") == 0);

    /* Digits are zero-padded, or alphabetical order breaks: "9" sorts after
     * "10". */
    t = ora_finta(2026, 1, 2, 3, 4, 5);
    CHECK(archivio_nome(nome, sizeof(nome), "C:\\log", "r", &t) > 0);
    CHECK(strcmp(nome, "C:\\log\\r-20260102-030405.log") == 0);
}

static void un_nome_troncato_non_si_costruisce(void)
{
    char nome[16];
    SYSTEMTIME t = ora_finta(2026, 8, 4, 14, 30, 59);

    /* A truncated name is not a missing name: it is a DIFFERENT name, and
     * would archive elsewhere or overwrite. */
    CHECK(archivio_nome(nome, sizeof(nome), "C:\\cartella\\lunga", "seriale", &t)
          == 0);
    CHECK(nome[0] == '\0');
    CHECK(archivio_nome(NULL, 10, "C:\\a", "b", &t) == 0);
    CHECK(archivio_nome(nome, sizeof(nome), NULL, "b", &t) == 0);
    CHECK(archivio_nome(nome, sizeof(nome), "C:\\a", NULL, &t) == 0);
    CHECK(archivio_nome(nome, sizeof(nome), "C:\\a", "b", NULL) == 0);
}

static void sposta_il_file_invece_di_cancellarlo(void)
{
    char base[MAX_PATH];
    char vivo[MAX_PATH];
    char arch[MAX_PATH];
    SYSTEMTIME t = ora_finta(2026, 8, 4, 14, 30, 59);
    char letto[MAX_PATH];  /* full path, not file contents */
    FILE *f;

    cartella_di_prova(base, sizeof(base), "pf-arch-1");
    togli_cartella(base);
    CreateDirectoryA(base, NULL);
    snprintf(vivo, sizeof(vivo), "%s\\seriale.log", base);
    snprintf(arch, sizeof(arch), "%s\\vecchi", base);
    scrivi(vivo, "la prova che non va perduta");

    CHECK(archivio_ruota(vivo, arch, "seriale", 5, &t));
    /* The active file is GONE: whoever reopens it finds it clean, which is
     * the property vm.c deleted it for. */
    CHECK(!esiste(vivo));
    CHECK(quanti_file(arch) == 1);

    /* And the contents are the previous ones: moved, not recreated empty. */
    f = fopen(arch, "rb");
    CHECK(f == NULL);   /* arch is a directory, not a file */
    snprintf(letto, sizeof(letto), "%s\\seriale-20260804-143059.log", arch);
    f = fopen(letto, "rb");
    CHECK(f != NULL);
    if (f) {
        char buf[64] = {0};

        CHECK(fread(buf, 1, sizeof(buf) - 1, f) > 0);
        CHECK(strcmp(buf, "la prova che non va perduta") == 0);
        fclose(f);
    }

    togli_cartella(base);
}

static void senza_file_da_archiviare_non_fa_niente(void)
{
    char base[MAX_PATH];
    char vivo[MAX_PATH];
    char arch[MAX_PATH];
    SYSTEMTIME t = ora_finta(2026, 8, 4, 14, 30, 59);

    cartella_di_prova(base, sizeof(base), "pf-arch-2");
    togli_cartella(base);
    CreateDirectoryA(base, NULL);
    snprintf(vivo, sizeof(vivo), "%s\\non-esiste.log", base);
    snprintf(arch, sizeof(arch), "%s\\vecchi", base);

    /* First launch ever: nothing to keep, and that is not an error to report.
     * Nor should an empty directory be created. */
    CHECK(!archivio_ruota(vivo, arch, "seriale", 5, &t));
    CHECK(!esiste(arch));

    togli_cartella(base);
}

static void pota_i_piu_vecchi_e_tiene_gli_ultimi(void)
{
    char base[MAX_PATH];
    char vivo[MAX_PATH];
    char arch[MAX_PATH];
    char atteso[MAX_PATH];
    int i;

    cartella_di_prova(base, sizeof(base), "pf-arch-3");
    togli_cartella(base);
    CreateDirectoryA(base, NULL);
    snprintf(vivo, sizeof(vivo), "%s\\seriale.log", base);
    snprintf(arch, sizeof(arch), "%s\\vecchi", base);

    /* Six rotations with increasing hours, cap of 3. */
    for (i = 1; i <= 6; i++) {
        SYSTEMTIME t = ora_finta(2026, 8, 4, (WORD)(10 + i), 0, 0);

        scrivi(vivo, "giro");
        CHECK(archivio_ruota(vivo, arch, "seriale", 3, &t));
    }

    CHECK(quanti_file(arch) == 3);
    /* And the THREE MOST RECENT are kept, not any three: without this check a
     * prune that deletes from the tail would pass with the same count. */
    snprintf(atteso, sizeof(atteso), "%s\\seriale-20260804-140000.log", arch);
    CHECK(esiste(atteso));
    snprintf(atteso, sizeof(atteso), "%s\\seriale-20260804-150000.log", arch);
    CHECK(esiste(atteso));
    snprintf(atteso, sizeof(atteso), "%s\\seriale-20260804-160000.log", arch);
    CHECK(esiste(atteso));
    snprintf(atteso, sizeof(atteso), "%s\\seriale-20260804-110000.log", arch);
    CHECK(!esiste(atteso));

    togli_cartella(base);
}

static void due_avvii_nello_stesso_secondo_non_si_sovrascrivono(void)
{
    char base[MAX_PATH];
    char vivo[MAX_PATH];
    char arch[MAX_PATH];
    SYSTEMTIME t = ora_finta(2026, 8, 4, 14, 30, 59);

    cartella_di_prova(base, sizeof(base), "pf-arch-4");
    togli_cartella(base);
    CreateDirectoryA(base, NULL);
    snprintf(vivo, sizeof(vivo), "%s\\seriale.log", base);
    snprintf(arch, sizeof(arch), "%s\\vecchi", base);

    /* Names have one-second resolution, and two launches within the same
     * second are possible (the shell retries startup up to three times).
     * Overwriting the first archive would destroy the very evidence we are
     * keeping: the second takes a suffix. */
    scrivi(vivo, "primo");
    CHECK(archivio_ruota(vivo, arch, "seriale", 5, &t));
    scrivi(vivo, "secondo");
    CHECK(archivio_ruota(vivo, arch, "seriale", 5, &t));

    CHECK(quanti_file(arch) == 2);

    togli_cartella(base);
}

static void un_tetto_a_zero_si_comporta_come_prima(void)
{
    char base[MAX_PATH];
    char vivo[MAX_PATH];
    char arch[MAX_PATH];
    SYSTEMTIME t = ora_finta(2026, 8, 4, 14, 30, 59);

    cartella_di_prova(base, sizeof(base), "pf-arch-5");
    togli_cartella(base);
    CreateDirectoryA(base, NULL);
    snprintf(vivo, sizeof(vivo), "%s\\seriale.log", base);
    snprintf(arch, sizeof(arch), "%s\\vecchi", base);
    scrivi(vivo, "niente da conservare");

    /* Cap of zero = "I want no archives": the active file is deleted as this
     * module used to do, and no directory is created. This is the way back to
     * the old behavior without removing the code. */
    CHECK(archivio_ruota(vivo, arch, "seriale", 0, &t));
    CHECK(!esiste(vivo));
    CHECK(!esiste(arch));

    togli_cartella(base);
}

/* Handle hygiene. Worth testing because the bug it prevents never shows up
 * where it lives: it surfaces as a file that will not move or a port already
 * in use, in a DIFFERENT session from the one that leaked the handle. A test
 * checking the flag costs one millisecond and closes the category. */
static void un_file_aperto_non_si_fa_ereditare(void)
{
    char percorso[MAX_PATH];
    char cartella[MAX_PATH];
    FILE *f;
    DWORD flag = 0;

    GetTempPathA(sizeof(cartella), cartella);
    snprintf(percorso, sizeof(percorso), "%sprova-eredita-%lu.txt", cartella,
             GetCurrentProcessId());
    f = fopen(percorso, "wb");
    CHECK(f != NULL);
    if (!f) {
        return;
    }

    /* BEFORE: an fopen file IS inheritable. If the CRT ever changed this
     * default, this line would fail and say why -- better than silently
     * discovering that the function below was no longer needed. */
    CHECK(GetHandleInformation((HANDLE)_get_osfhandle(_fileno(f)), &flag));
    CHECK((flag & HANDLE_FLAG_INHERIT) != 0);

    archivio_non_ereditare(f);

    flag = 0;
    CHECK(GetHandleInformation((HANDLE)_get_osfhandle(_fileno(f)), &flag));
    CHECK((flag & HANDLE_FLAG_INHERIT) == 0);

    fclose(f);
    DeleteFileA(percorso);

    /* A null pointer must not crash anything: log.c calls this right after an
     * fopen that can fail, and stopping there would be worse. */
    archivio_non_ereditare(NULL);
}

int main(void)
{
    il_nome_porta_la_data_ordinabile();
    un_nome_troncato_non_si_costruisce();
    sposta_il_file_invece_di_cancellarlo();
    senza_file_da_archiviare_non_fa_niente();
    pota_i_piu_vecchi_e_tiene_gli_ultimi();
    due_avvii_nello_stesso_secondo_non_si_sovrascrivono();
    un_tetto_a_zero_si_comporta_come_prima();
    un_file_aperto_non_si_fa_ereditare();

    printf("test-archivio: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
