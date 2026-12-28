/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-drop.c -- drop-orchestration decisions.
 *
 * A real drop requires an HDROP, valid only inside the process that created
 * it, and a real copy requires a VM: those are verified on the live product.
 * Here we test the cap, size formatting, and prompt message -- the things the
 * user reads before saying yes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static void il_tetto_e_provato_sui_confini(void)
{
    /* EXACT BOUNDARIES, not a middle value: on the adb-port ban boundaries
     * this mistake was already made in this repo, and an off-by-one would have
     * slipped through. */
    CHECK(!rilascio_tetto_superato(16, 0));
    CHECK(rilascio_tetto_superato(17, 0));
    CHECK(!rilascio_tetto_superato(1, 2000));
    CHECK(rilascio_tetto_superato(1, 2001));
    CHECK(!rilascio_tetto_superato(0, 0));
}

static void scrive_la_taglia_in_inglese(void)
{
    char t[32];

    CHECK(rilascio_taglia(t, sizeof(t), 0) > 0);
    CHECK(strcmp(t, "0 bytes") == 0);
    CHECK(rilascio_taglia(t, sizeof(t), 1) > 0);
    CHECK(strcmp(t, "1 byte") == 0);
    CHECK(rilascio_taglia(t, sizeof(t), 1023) > 0);
    CHECK(strcmp(t, "1023 bytes") == 0);
    CHECK(rilascio_taglia(t, sizeof(t), 1024) > 0);
    CHECK(strcmp(t, "1.0 KB") == 0);
    CHECK(rilascio_taglia(t, sizeof(t), 1536) > 0);
    CHECK(strcmp(t, "1.5 KB") == 0);
    CHECK(rilascio_taglia(t, sizeof(t), 1048576) > 0);
    CHECK(strcmp(t, "1.0 MB") == 0);
    /* 1.3 GB: the number from the spec example. Exactly 1.3 GiB is
     * 1395864371.2 bytes, so the first integer reaching it is ...72. */
    CHECK(rilascio_taglia(t, sizeof(t), 1395864372LL) > 0);
    CHECK(strcmp(t, "1.3 GB") == 0);
    /* ONE BYTE BELOW, and the answer changes: size TRUNCATES, it does not
     * round. This case exists because the plan got this exact point wrong, and
     * without it someone would switch to rounding thinking they are fixing a
     * bug. Truncation is deliberate: "1.2 GB" never promises more space than
     * needed. */
    CHECK(rilascio_taglia(t, sizeof(t), 1395864371LL) > 0);
    CHECK(strcmp(t, "1.2 GB") == 0);
    /* Boundary between KB and MB: 1048575 bytes is one byte below 1 MiB and
     * must stay KB, or the unit jumps one byte too early. */
    CHECK(rilascio_taglia(t, sizeof(t), 1048575) > 0);
    CHECK(strcmp(t, "1023.9 KB") == 0);
    /* The TB branch, the last unit in the array: without this case an index
     * bug could reach it with no test noticing. */
    CHECK(rilascio_taglia(t, sizeof(t), 2199023255552LL) > 0);
    CHECK(strcmp(t, "2.0 TB") == 0);
    /* A negative size does not exist: write zero, not an absurd number. */
    CHECK(rilascio_taglia(t, sizeof(t), -1) > 0);
    CHECK(strcmp(t, "0 bytes") == 0);
}

static void il_messaggio_dei_soli_apk(void)
{
    Piano p;
    char m[512];

    memset(&p, 0, sizeof(p));
    p.voci_apk = 1;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) > 0);
    CHECK(strcmp(m, "Install 1 app in Android?") == 0);
    /* No overwrite warning: nothing is being copied, and adb install -r
     * preserves data. Showing it would be false. */
    CHECK(strstr(m, "removed") == NULL);

    p.voci_apk = 3;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) > 0);
    CHECK(strcmp(m, "Install 3 apps in Android?") == 0);
}

static void il_messaggio_dei_soli_file(void)
{
    Piano p;
    char m[512];

    memset(&p, 0, sizeof(p));
    p.voci_file = 1;
    p.file_totali = 1;
    p.byte = 1048576;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) > 0);
    CHECK(strstr(m, "Copy 1 file (1.0 MB) to /sdcard/Download?") == m);
    /* The warning is ALWAYS shown when copying: no overwrite should happen
     * without the user reading it. */
    CHECK(strstr(m, RIL_AVVISO) != NULL);

    p.file_totali = 214;
    p.byte = 1395864372LL;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) > 0);
    CHECK(strstr(m, "Copy 214 files (1.3 GB)") == m);
    CHECK(strstr(m, RIL_AVVISO) != NULL);
}

static void il_messaggio_del_rilascio_misto(void)
{
    Piano p;
    char m[512];

    memset(&p, 0, sizeof(p));
    p.voci_apk = 1;
    p.voci_file = 2;
    p.file_totali = 214;
    p.byte = 1395864372LL;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) > 0);
    /* BOTH actions stated in ONE dialog: the user's decision, preventing the
     * case "it did one part and stayed silent about the other". */
    CHECK(strstr(m, "Install 1 app") == m);
    CHECK(strstr(m, "copy 214 files (1.3 GB)") != NULL);
    CHECK(strstr(m, RIL_AVVISO) != NULL);

    p.voci_apk = 2;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) > 0);
    CHECK(strstr(m, "Install 2 apps") == m);
}

static void un_piano_vuoto_non_produce_un_dialogo(void)
{
    Piano p;
    char m[512];

    memset(&p, 0, sizeof(p));
    /* Without this branch the message would say "Install 0 apps and copy 0
     * files", a dialog asking permission to do nothing. */
    CHECK(rilascio_messaggio(m, sizeof(m), &p) == 0);
    CHECK(m[0] == '\0');
    CHECK(rilascio_messaggio(NULL, 10, &p) == 0);
    CHECK(rilascio_messaggio(m, sizeof(m), NULL) == 0);
}

static void un_messaggio_troncato_non_si_costruisce(void)
{
    Piano p;
    char m[8];

    memset(&p, 0, sizeof(p));
    p.voci_apk = 1;
    CHECK(rilascio_messaggio(m, sizeof(m), &p) == 0);
    CHECK(m[0] == '\0');
}

/* The test builds its own tree: a fake tree under Windows temp is the only way
 * to test traversal without depending on what is on the runner's disk. */
static void scrivi_file(const wchar_t *percorso, int byte)
{
    HANDLE h = CreateFileW(percorso, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    char zero[64];
    DWORD scritti;
    int resta = byte;

    memset(zero, 0, sizeof(zero));
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    while (resta > 0) {
        DWORD quanti = (DWORD)(resta > 64 ? 64 : resta);

        if (!WriteFile(h, zero, quanti, &scritti, NULL) || scritti == 0) {
            break;
        }
        resta -= (int)scritti;
    }
    CloseHandle(h);
}

static void costruisci_albero(const wchar_t *radice, int quanti)
{
    wchar_t p[MAX_PATH];
    int i;

    CreateDirectoryW(radice, NULL);
    _snwprintf(p, MAX_PATH, L"%s\\dentro", radice);
    CreateDirectoryW(p, NULL);
    for (i = 0; i < quanti; i++) {
        /* Half in the root and half in the subfolder, so the test covers
         * recursion too and not just counting. */
        if (i % 2 == 0) {
            _snwprintf(p, MAX_PATH, L"%s\\f%d.bin", radice, i);
        } else {
            _snwprintf(p, MAX_PATH, L"%s\\dentro\\f%d.bin", radice, i);
        }
        scrivi_file(p, 100);
    }
}

static void togli_albero(const wchar_t *radice)
{
    wchar_t cmd[MAX_PATH + 64];
    int n;

    /* Empty-path guard: without it, an "rd /s /q" with an empty root would hit
     * the root of the current drive. Not theoretical -- percorso_temporaneo
     * reaches here if TEMP exists but is EMPTY, in which case _wgetenv does
     * NOT return NULL and the fallback does not trigger. */
    if (!radice || !radice[0] || wcslen(radice) < 8) {
        printf("test-rilascio: RIFIUTO di cancellare '%ls': percorso troppo "
               "corto\n", radice ? radice : L"(nullo)");
        return;
    }
    n = _snwprintf(cmd, MAX_PATH + 64, L"cmd /c rd /s /q \"%ls\" 2>nul", radice);
    if (n < 0 || n >= MAX_PATH + 64) {
        return;
    }
    _wsystem(cmd);
}

static void percorso_temporaneo(wchar_t *dove, int max, const wchar_t *nome)
{
    const wchar_t *tmp = _wgetenv(L"TEMP");
    int n;

    /* Reject the EMPTY string too, not just NULL: with TEMP="" the path would
     * become "\nome" and togli_albero would delete from the drive root. */
    if (!tmp || !tmp[0]) {
        tmp = L"C:\\Windows\\Temp";
    }
    n = _snwprintf(dove, max, L"%ls\\%ls", tmp, nome);
    if (n < 0 || n >= max) {
        dove[0] = L'\0';
    }
}

/* A tree deeper than the recursion limit, built by nesting folders: tests the
 * UNCERTAIN outcome, which the drop must reject. */
static void costruisci_albero_profondo(const wchar_t *radice, int quanto)
{
    wchar_t p[MAX_PATH];
    int i;

    _snwprintf(p, MAX_PATH, L"%ls", radice);
    CreateDirectoryW(p, NULL);
    for (i = 0; i < quanto; i++) {
        wchar_t sotto[MAX_PATH];

        if (_snwprintf(sotto, MAX_PATH, L"%ls\\a", p) >= MAX_PATH) {
            return;
        }
        if (!CreateDirectoryW(sotto, NULL)) {
            return;
        }
        _snwprintf(p, MAX_PATH, L"%ls", sotto);
    }
    /* One file at the bottom: what adb would copy and we would miss counting. */
    if (_snwprintf(p, MAX_PATH, L"%ls\\infondo.bin", p) < MAX_PATH) {
        scrivi_file(p, 10);
    }
}

static void percorre_un_albero_contando_file_e_byte(void)
{
    wchar_t radice[MAX_PATH];
    int file = 0;
    long long byte = 0;

    percorso_temporaneo(radice, MAX_PATH, L"pf-albero");
    togli_albero(radice);
    costruisci_albero(radice, 10);

    CHECK(rilascio_percorri(radice, RIL_MAX_ALBERO, &file, &byte)
          == RIL_ALBERO_COMPLETO);
    CHECK(file == 10);
    /* 100 bytes per file, and the subfolder does NOT count as a file. */
    CHECK(byte == 1000);

    togli_albero(radice);
}

static void si_ferma_quando_supera_il_tetto(void)
{
    wchar_t radice[MAX_PATH];
    int file = 0;
    long long byte = 0;

    percorso_temporaneo(radice, MAX_PATH, L"pf-albero-tetto");
    togli_albero(radice);
    costruisci_albero(radice, 10);

    /* With the cap at 4, traversal must stop and REPORT it via its return
     * code: past the cap the drop is rejected anyway, and continuing to count
     * would burn time inside wndproc. */
    CHECK(rilascio_percorri(radice, 4, &file, &byte) == RIL_ALBERO_TETTO);
    CHECK(file <= 5);

    togli_albero(radice);
}

static void una_cartella_che_non_si_legge_rende_il_conteggio_incerto(void)
{
    int file = 7;
    long long byte = 7;

    /* NOT "zero files, all good": this is the finding from the review. If we
     * could not count, adb might copy more than declared, and a small count
     * would compute too short a timeout and a dialog promising less than the
     * truth. The caller must reject. */
    CHECK(rilascio_percorri(L"Z:\\non\\esiste", RIL_MAX_ALBERO, &file, &byte)
          == RIL_ALBERO_INCERTO);
    CHECK(file == 0);
    CHECK(byte == 0);
    CHECK(rilascio_percorri(NULL, RIL_MAX_ALBERO, &file, &byte)
          == RIL_ALBERO_INCERTO);
    CHECK(rilascio_percorri(L"Z:\\x", RIL_MAX_ALBERO, NULL, &byte)
          == RIL_ALBERO_INCERTO);
}

static void un_albero_troppo_profondo_e_incerto(void)
{
    wchar_t radice[MAX_PATH];
    int file = 0;
    long long byte = 0;

    percorso_temporaneo(radice, MAX_PATH, L"pf-profondo");
    togli_albero(radice);
    /* Past RIL_PROFONDITA (32): the file at the bottom exists and adb would
     * copy it, so stopping and reporting "all counted" would be a lie. */
    costruisci_albero_profondo(radice, 40);

    CHECK(rilascio_percorri(radice, RIL_MAX_ALBERO, &file, &byte)
          == RIL_ALBERO_INCERTO);

    togli_albero(radice);
}

static void quanto_costa_percorrere_il_tetto(void)
{
    wchar_t radice[MAX_PATH];
    LARGE_INTEGER frequenza, prima, dopo;
    int file = 0;
    long long byte = 0;

    percorso_temporaneo(radice, MAX_PATH, L"pf-albero-2000");
    togli_albero(radice);
    costruisci_albero(radice, RIL_MAX_ALBERO);

    QueryPerformanceFrequency(&frequenza);
    QueryPerformanceCounter(&prima);
    CHECK(rilascio_percorri(radice, RIL_MAX_ALBERO, &file, &byte)
          == RIL_ALBERO_COMPLETO);
    QueryPerformanceCounter(&dopo);

    CHECK(file == RIL_MAX_ALBERO);
    /* MEASURE and PRINT, do not assert a threshold: timing depends on the
     * machine and filesystem cache, and a test asserting timing flakes. The
     * number helps decide whether RIL_MAX_ALBERO holds up. */
    printf("test-rilascio: percorsi %d file in %.1f ms\n", file,
           (double)(dopo.QuadPart - prima.QuadPart) * 1000.0 /
           (double)frequenza.QuadPart);

    togli_albero(radice);
}

/* THE GUARD, and this test exists because the gesture could NOT be performed.
 *
 * Rejection during startup was supposed to be tested by dropping a file during
 * the thirty-five seconds between launch and "Android is ready": when tried,
 * the drop arrived three minutes later and the window had already closed.
 * Instead of chasing the stopwatch we test the function directly, possible by
 * DESIGN: state is PASSED IN as a parameter, so here we pass every possible
 * state without launching a VM. If state had been read via vm_stato() inside
 * the module, this test could not exist.
 *
 * Only NOT-ready states are tested: with VM_PRONTO the function would take the
 * lock and spawn a thread talking to adb, which we do not want in a VM-less
 * test.
 *
 * LIMITATION OF THIS TEST, measured by breaking the guard on purpose: if the
 * guard fails, ONE CHECK out of eight fails, not eight. The first call passes
 * and acquires the lock, and the other seven are rejected BY THAT -- right
 * rejection for the wrong reason. A single FAIL here must therefore be read as
 * "the guard is gone", not "one case out of eight is broken". */
static void il_guardiano_rifiuta_se_android_non_e_pronto(void)
{
    Config c;
    Piano p;
    const VmStato non_pronti[] = {
        VM_PREPARA, VM_AVVIA, VM_ATTESA_KERNEL, VM_ATTESA_ANDROID,
        VM_SPEGNIMENTO, VM_USCITO, VM_MORTA, VM_FALLITA
    };
    int i;

    config_default(&c);
    memset(&p, 0, sizeof(p));
    p.voci_file = 1;
    p.file_totali = 1;
    p.byte = 44;
    p.file_voce[0] = 1;
    snprintf(p.file[0], MAX_PATH, "%s", "C:\\prove\\appunti.txt");

    for (i = 0; i < (int)(sizeof(non_pronti) / sizeof(non_pronti[0])); i++) {
        CHECK(!rilascio_avvia(&c, &p, non_pronti[i]));
    }
}

static void gli_argomenti_assurdi_non_avviano_niente(void)
{
    Config c;
    Piano p;

    config_default(&c);
    memset(&p, 0, sizeof(p));

    /* An empty plan does not spawn a thread even when the guest is ready:
     * there is nothing to do, and taking the lock for nothing would hold it
     * busy. */
    CHECK(!rilascio_avvia(&c, &p, VM_PRONTO));
    CHECK(!rilascio_avvia(NULL, &p, VM_PRONTO));
    CHECK(!rilascio_avvia(&c, NULL, VM_PRONTO));
}

int main(void)
{
    il_tetto_e_provato_sui_confini();
    scrive_la_taglia_in_inglese();
    il_messaggio_dei_soli_apk();
    il_messaggio_dei_soli_file();
    il_messaggio_del_rilascio_misto();
    un_piano_vuoto_non_produce_un_dialogo();
    un_messaggio_troncato_non_si_costruisce();
    percorre_un_albero_contando_file_e_byte();
    si_ferma_quando_supera_il_tetto();
    una_cartella_che_non_si_legge_rende_il_conteggio_incerto();
    un_albero_troppo_profondo_e_incerto();
    quanto_costa_percorrere_il_tetto();
    il_guardiano_rifiuta_se_android_non_e_pronto();
    gli_argomenti_assurdi_non_avviano_niente();

    printf("test-rilascio: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
