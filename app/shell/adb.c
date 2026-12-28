/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* adb.c -- the channel to the guest.
 *
 * WHY ITS OWN MODULE: it is the only piece depending on a third-party
 * executable. Isolating it makes the dependency replaceable -- today adb.exe,
 * tomorrow a channel of our own over virtio-serial -- without touching anything
 * else.
 *
 * WHY adb AND NOT THE QEMU MONITOR. Measured on this machine:
 *     sendkey volumeup/home via monitor  keys ARRIVE at the guest kernel on
 *                                        /dev/input/event0, and Android IGNORES them
 *     adb shell input keyevent           WORKS: power toggles Awake -> Asleep ->
 *                                        Awake, home and back change focus
 *     system_powerdown via monitor       IGNORED, Android has no ACPI daemon
 *     adb shell reboot -p                clean shutdown, QEMU exits on its own in 7 s
 * Why real hardware keys are ignored is unknown: the device is classified as
 * KEYBOARD | ALPHAKEY with Generic.kl. The measurement decides anyway.
 *
 * WHY ONE PROCESS PER COMMAND. Costs 100-300 ms, noticeable on a button. The
 * alternative -- keeping an "adb shell" session open and writing into it -- is
 * intentionally outside v1: first measure whether it actually bothers users. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

/* Speed floor used to convert size into time.
 *
 * MEASURED on 04/08/2026 with INCOMPRESSIBLE data -- zeros gave 1176 MB/s
 * because adb push compresses by default, measuring the source instead of the
 * channel: 115 MB/s on 200 MB warm cache, 84 on 600 MB, 57 on 200 MB cold,
 * 30.8 on 1.2 GB by hand, and **27.9 on 1.2 GB through the product**, slowest
 * of all and the one that matters most -- throughput drops as file size grows
 * (app/misure/pf-misure-preliminari.md). Ten is 2.8x below that value: that is
 * the real margin, not the 6x you would get looking only at small files. A
 * timeout must forgive a loaded machine and kill only what is stuck, so the
 * number is always picked from the worst MEASURED case -- and if a case slower
 * than 10 MB/s ever appears, this comment shows the margin was 2.8x, not
 * infinite. */
#define ADB_PAVIMENTO_BS (10 * 1024 * 1024)

/* Size-independent part: process startup, adb server handshake, response. Same
 * number as the short-command timeout, and not by coincidence -- it is the
 * same cost. */
#define ADB_BASE_MS      20000

/* Per-FILE cost that bytes do not capture.
 *
 * MEASURED on 04/08/2026: 500 small files pushed as a folder cost 3.44 s,
 * ~6.9 ms each, while bytes barely matter (50 KB total). Without this term a
 * folder at the 2000-file cap would get only the 20 s base against ~14 s
 * measured: works on this machine and breaks on a slower one, logging "no
 * answer in 20 s" -- the very confusing error this timeout exists to avoid.
 *
 * Forty is SIX times the measured 6.9 ms. The byte floor, by contrast, has a
 * 2.8x margin (see above): the two margins are NOT equal, and claiming they
 * were was false. They differ because they come from two different
 * measurements, and the tighter one is bytes, where throughput degrades with
 * file size. */
#define ADB_PER_FILE_MS  40

/* Cap: one hour. Not for a huge file (the guest holds 4 GB, which is seven
 * minutes at the floor) but for when an incoming size is bogus. */
#define ADB_TETTO_MS     3600000

unsigned adb_scadenza_trasferimento(long long byte, int file)
{
    long long ms = ADB_BASE_MS;

    if (byte <= 0 && file <= 0) {
        return ADB_BASE_MS;
    }
    /* Check BEFORE multiplying, or byte * 1000 would overflow long long on an
     * absurd size -- and a timeout computed from an overflow would be SHORT,
     * killing a healthy transfer. */
    if (byte > (long long)ADB_TETTO_MS * ADB_PAVIMENTO_BS / 1000) {
        return ADB_TETTO_MS;
    }
    if (byte > 0) {
        ms += byte * 1000 / ADB_PAVIMENTO_BS;
    }
    if (file > 0) {
        ms += (long long)file * ADB_PER_FILE_MS;
    }
    if (ms > ADB_TETTO_MS) {
        return ADB_TETTO_MS;
    }
    return (unsigned)ms;
}

/* Runs a command and captures stdout. Returns exit code, or -1 if the process
 * failed to start or did not reply before the deadline.
 *
 * scadenza_ms: 0 = the usual 20 s (short commands, synchronous on the window
 * thread, so they need a short limit). A positive value is chosen by the
 * caller from transfer size, and runs on a thread so a long deadline freezes
 * nothing.
 *
 * WHY NOT AN IDLE TIMEOUT, which would be better: it would distinguish "slow"
 * from "stuck", but requires a progress signal that DOES NOT EXIST -- measured
 * on 04/08/2026, adb prints no progress to a redirected pipe (600 MB, seven
 * seconds of silent pipe), and its only flag (-q) suppresses progress rather
 * than requesting it. */
static int esegui_catturando(const char *riga, char *uscita, int max,
                             unsigned scadenza_ms)
{
    HANDLE leggi = NULL, scrivi = NULL;
    SECURITY_ATTRIBUTES sa = {0};
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    char *copia;
    DWORD codice = (DWORD)-1;
    int scritti = 0;
    ULONGLONG scadenza;
    bool scaduto = false;

    if (uscita && max > 0) {
        uscita[0] = '\0';
    }

    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&leggi, &scrivi, &sa, 0)) {
        return -1;
    }
    /* Read end must NOT be inherited: if it were, the child would hold a copy
     * and our ReadFile would never see EOF -- waiting forever on a pipe nobody
     * closes. */
    SetHandleInformation(leggi, HANDLE_FLAG_INHERIT, 0);

    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;   /* no flashing console window */
    si.hStdOutput = scrivi;
    si.hStdError = scrivi;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    /* CreateProcessA mutates its command-line buffer: pass a copy. */
    copia = _strdup(riga);
    if (!copia) {
        CloseHandle(leggi);
        CloseHandle(scrivi);
        return -1;
    }

    if (!CreateProcessA(NULL, copia, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        registro_riga(REG_GUSCIO, "adb: cannot start (%lu): %s",
                      GetLastError(), riga);
        free(copia);
        CloseHandle(leggi);
        CloseHandle(scrivi);
        return -1;
    }
    /* Close our write end right away: while it stays open here, the pipe never
     * reaches EOF and reading never terminates. */
    CloseHandle(scrivi);

    /* Previously this was a blocking ReadFile with no timeout: it looked safe
     * because WaitForSingleObject(pi.hProcess, 20000) below seemed to enforce
     * a 20 s cap. It did not: that wait is only reached AFTER the read loop
     * ends, and the loop ends only on pipe EOF, i.e., when the child closes
     * stdout (in practice: when it exits). A wedged adb.exe holding stdout open
     * without writing blocks ReadFile forever, and the promised timeout is
     * never evaluated: since this call is synchronous on the window thread,
     * the whole shell hangs.
     *
     * Fix: never block waiting for bytes. First ask PeekNamedPipe how many
     * bytes are available (works on anonymous CreatePipe pipes too), read ONLY
     * that amount if positive, and otherwise check whether the process exited
     * or the absolute deadline passed, sleeping briefly between polls to avoid
     * spinning a core. Always check available bytes BEFORE "process exited":
     * if the child exited leaving bytes in the pipe, those must be read before
     * declaring EOF or the tail of output is lost. */
    scadenza = GetTickCount64() + (scadenza_ms ? scadenza_ms : ADB_BASE_MS);

    for (;;) {
        DWORD disponibili = 0;
        char pezzo[512];
        DWORD letti;

        if (!PeekNamedPipe(leggi, NULL, 0, NULL, &disponibili, NULL)) {
            break;  /* broken pipe: child closed stdout, EOF */
        }

        if (disponibili > 0) {
            DWORD da_leggere = disponibili < sizeof(pezzo)
                                ? disponibili : (DWORD)sizeof(pezzo);

            if (!ReadFile(leggi, pezzo, da_leggere, &letti, NULL) || !letti) {
                break;
            }
            if (uscita && max > 1) {
                int spazio = max - 1 - scritti;

                if (spazio > 0) {
                    DWORD copiare = (DWORD)spazio;

                    if (letti < copiare) {
                        copiare = letti;
                    }
                    memcpy(uscita + scritti, pezzo, copiare);
                    scritti += (int)copiare;
                }
                /* If space ran out, discard excess but KEEP reading (no
                 * "break"): stopping would fill the system pipe buffer as soon
                 * as output exceeds it, blocking adb.exe in WriteFile waiting
                 * for a reader that never returns -- the same hang this
                 * function must avoid, caused by us. */
            }
            continue;
        }

        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            break;  /* nothing buffered and process already exited */
        }

        if (GetTickCount64() >= scadenza) {
            /* Print the actual seconds, not a hardcoded value: between a
             * button's 20 s and a 1 GB file's minutes, log readers need to
             * know which limit fired. */
            registro_riga(REG_GUSCIO,
                          "adb: no answer in %u s, killing the process: %s",
                          (unsigned)((scadenza_ms ? scadenza_ms : ADB_BASE_MS)
                                     / 1000), riga);
            TerminateProcess(pi.hProcess, (UINT)-1);
            scaduto = true;
            break;
        }

        Sleep(10);
    }

    if (uscita && max > 1) {
        uscita[scritti] = '\0';
    }

    if (!scaduto) {
        /* The pipe may have broken (PeekNamedPipe branch above) while the
         * process is still alive, e.g., if it redirected stdout elsewhere:
         * without waiting here GetExitCodeProcess could read STILL_ACTIVE.
         * Wait only for the time remaining until the deadline so the limit
         * still applies in this rare case. */
        ULONGLONG adesso = GetTickCount64();
        DWORD rimanente = adesso < scadenza ? (DWORD)(scadenza - adesso) : 0;

        if (WaitForSingleObject(pi.hProcess, rimanente) == WAIT_TIMEOUT) {
            registro_riga(REG_GUSCIO,
                          "adb: no answer in %u s, killing the process: %s",
                          (unsigned)((scadenza_ms ? scadenza_ms : ADB_BASE_MS)
                                     / 1000), riga);
            TerminateProcess(pi.hProcess, (UINT)-1);
            scaduto = true;
        }
    }

    if (scaduto) {
        /* A silently killed process is indistinguishable from one that
         * answered no: wait for termination to finish and return -1, never the
         * exit code (meaningless after TerminateProcess). */
        WaitForSingleObject(pi.hProcess, INFINITE);
        codice = (DWORD)-1;
    } else {
        GetExitCodeProcess(pi.hProcess, &codice);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(leggi);
    free(copia);
    return (int)codice;
}

/* Builds the path of nome in the current executable's folder into dove.
 * SINGLE implementation: adb_percorso (below) and config.txt loading in main.c
 * share it instead of each repeating "find last backslash in
 * GetModuleFileNameA".
 *
 * THE SYMPTOM THIS SHARING AVOIDS: without it, main.c read config.txt relative
 * to the CURRENT directory while adb.exe (below) was looked up next to the
 * EXECUTABLE -- two different conventions for "the file next to me". Images
 * under guest/images/... require cwd = project root, where config.txt is not;
 * running from runtime/bin/ finds config.txt but misses the images. No cwd
 * works for both: the config.txt shipped by the product (runtime/bin/config.txt,
 * the only one .gitignore keeps on purpose) did NOTHING, and --config could
 * only show defaults. */
void guscio_percorso_accanto(const char *nome, char *dove, int max)
{
    char eseguibile[MAX_PATH];
    char *barra;

    GetModuleFileNameA(NULL, eseguibile, sizeof(eseguibile));
    barra = strrchr(eseguibile, '\\');
    if (barra) {
        *(barra + 1) = '\0';
    } else {
        eseguibile[0] = '\0';
    }
    snprintf(dove, max, "%s%s", eseguibile, nome);
}

/* See this function's comment in shell.h for why (final-review Blocker 3).
 * Three trims at the last backslash: the first drops the filename, the other
 * two climb past "bin" and "runtime". */
bool guscio_radice_calcola(const char *eseguibile, char *radice, int max)
{
    char tmp[MAX_PATH];
    char *barra;
    int taglio;

    if (!eseguibile || !radice || max <= 0) {
        return false;
    }
    snprintf(tmp, sizeof(tmp), "%s", eseguibile);
    for (taglio = 0; taglio < 3; taglio++) {
        barra = strrchr(tmp, '\\');
        if (!barra) {
            return false;
        }
        *barra = '\0';
    }
    snprintf(radice, max, "%s", tmp);
    return true;
}

/* See this function's comment in shell.h for why. */
bool guscio_radice_verifica(const char *radice, char *provato, int max)
{
    if (!radice || !provato || max <= 0) {
        return false;
    }
    snprintf(provato, max, "%s\\runtime\\bin\\config.txt", radice);
    return GetFileAttributesA(provato) != INVALID_FILE_ATTRIBUTES;
}

/* See this function's comment in shell.h for why and for the required order
 * relative to registro_apri(). */
bool guscio_radice_imposta(char *radice, int max_radice, char *provato,
                           int max_provato)
{
    char eseguibile[MAX_PATH];

    GetModuleFileNameA(NULL, eseguibile, sizeof(eseguibile));
    if (!guscio_radice_calcola(eseguibile, radice, max_radice)) {
        /* No computable root: the path searched, for the message, is the
         * executable itself -- that is all we know. */
        snprintf(provato, max_provato, "%s", eseguibile);
        return false;
    }
    if (!guscio_radice_verifica(radice, provato, max_provato)) {
        return false;
    }
    SetCurrentDirectoryA(radice);
    return true;
}

void adb_percorso(char *dove, int max)
{
    /* adb.exe lives next to our executable, not on PATH: the product ships it,
     * and relying on PATH would pick up some other installation's adb, perhaps
     * with a different protocol. */
    guscio_percorso_accanto("adb.exe", dove, max);
}

/* Command line in a pure function so it is testable without running anything:
 * that is the part that can fail silently. Quotes around adb's path are not
 * ornament -- adb.exe lives in a folder with spaces. */
int adb_riga(char *dest, int max, const char *adb, int porta, const char *coda)
{
    int n;

    if (!dest || max <= 0 || !adb || !coda) {
        return 0;
    }
    n = snprintf(dest, (size_t)max, "\"%s\" -s 127.0.0.1:%d %s", adb, porta, coda);
    if (n < 0 || n >= max) {
        dest[0] = '\0';
        return 0;
    }
    return n;
}

/* Last non-empty line of adb output.
 *
 * Lives here and not in apk.c -- where it used to live as apk_ultima_riga --
 * because it describes how adb WRITES, not what we asked it: both APK install
 * and file copy use it independently. The old name lied about who owned it. */
int adb_ultima_riga(const char *uscita, char *dest, int max)
{
    const char *fine;
    const char *inizio;
    size_t quanti;

    if (!dest || max <= 0) {
        return 0;
    }
    dest[0] = '\0';
    if (!uscita) {
        return 0;
    }

    /* Walk from the END: the line that matters is the last one, and trailing
     * blank lines (adb leaves them) must not beat the real message. Strip \r
     * too because adb on Windows ends lines with \r\n, and a \r inside a log
     * line prints a newline mid-text. */
    fine = uscita + strlen(uscita);
    while (fine > uscita && (fine[-1] == '\n' || fine[-1] == '\r')) {
        fine--;
    }
    if (fine == uscita) {
        return 0;
    }
    inizio = fine;
    while (inizio > uscita && inizio[-1] != '\n' && inizio[-1] != '\r') {
        inizio--;
    }

    quanti = (size_t)(fine - inizio);
    if (quanti > (size_t)max - 1) {
        quanti = (size_t)max - 1;
    }
    memcpy(dest, inizio, quanti);
    dest[quanti] = '\0';
    return (int)quanti;
}

bool adb_esegui_grezzo(const Config *c, const char *coda, char *uscita, int max)
{
    char adb[MAX_PATH];
    char riga[1024];

    adb_percorso(adb, sizeof(adb));
    if (!adb_riga(riga, sizeof(riga), adb, c->porta_adb, coda)) {
        /* Before this check an overly long command was TRUNCATED by snprintf
         * and run anyway: a different command than asked, with nobody saying
         * so. */
        registro_riga(REG_GUSCIO, "adb: command too long, not run");
        return false;
    }
    /* Zero = the usual 20 s. This is the path for short commands, synchronous
     * on the window thread: their limit must stay short. */
    return esegui_catturando(riga, uscita, max, 0) == 0;
}

/* Like adb_esegui_grezzo but with a CALLER-specified timeout.
 *
 * Used by push and install, the two operations that can legitimately take
 * minutes. A large APK used to blow past the 20 s cap and get killed
 * mid-install: a latent drag-and-drop APK bug, closed here. A long timeout
 * freezes nothing because this path is called from a thread; calling it from
 * wndproc would freeze the window for the full duration. */
bool adb_esegui_a_lungo(const Config *c, const char *coda, char *uscita,
                        int max, unsigned scadenza_ms)
{
    char adb[MAX_PATH];
    char riga[1024];

    if (!c || !coda) {
        return false;
    }
    adb_percorso(adb, sizeof(adb));
    if (!adb_riga(riga, sizeof(riga), adb, c->porta_adb, coda)) {
        registro_riga(REG_GUSCIO, "adb: command too long, not run");
        return false;
    }
    return esegui_catturando(riga, uscita, max, scadenza_ms) == 0;
}

/* WHY IT DELEGATES instead of building the line itself: "install" is not a
 * shell command, so a variant without leading "shell" was needed anyway. Two
 * places building the same command line are two places that eventually
 * diverge. */
bool adb_esegui(const Config *c, const char *comando, char *uscita, int max)
{
    char coda[1024];
    int n = snprintf(coda, sizeof(coda), "shell %s", comando);

    if (n < 0 || n >= (int)sizeof(coda)) {
        return false;
    }
    return adb_esegui_grezzo(c, coda, uscita, max);
}

/* Connects. adb does not auto-connect to a TCP address: without this call
 * every command replies "device not found". */
static bool adb_collega(const Config *c)
{
    char adb[MAX_PATH];
    char riga[512];

    adb_percorso(adb, sizeof(adb));
    snprintf(riga, sizeof(riga),
             "\"%s\" connect 127.0.0.1:%d", adb, c->porta_adb);
    return esegui_catturando(riga, NULL, 0, 0) == 0;
}

bool adb_pronto(const Config *c)
{
    char uscita[64];

    if (!adb_esegui(c, "getprop sys.boot_completed", uscita, sizeof(uscita))) {
        adb_collega(c);
        if (!adb_esegui(c, "getprop sys.boot_completed", uscita, sizeof(uscita))) {
            return false;
        }
    }
    return strchr(uscita, '1') != NULL;
}

bool adb_keyevent(const Config *c, const char *keycode)
{
    char comando[128];

    snprintf(comando, sizeof(comando), "input keyevent %s", keycode);
    if (!adb_esegui(c, comando, NULL, 0)) {
        registro_riga(REG_GUSCIO, "adb: %s not delivered", keycode);
        return false;
    }
    registro_riga(REG_GUSCIO, "adb: %s", keycode);
    return true;
}

bool adb_spegni(const Config *c)
{
    registro_riga(REG_GUSCIO, "shutting Android down (reboot -p)");
    return adb_esegui(c, "reboot -p", NULL, 0);
}

struct AdbCliente {
    HANDLE processo;
    HANDLE lettura;
    bool finito;
    AdbSpegniStato esito;
    char ultima[256];
    const char *operazione;
    bool uscita_troncata;
};

static AdbSpegnimento *adb_cliente_avvia(const Config *c, const char *coda,
                                        bool seleziona_guest, const char *operazione)
{
    char adb[MAX_PATH], riga[1024];
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    HANDLE scrittura = NULL;
    AdbSpegnimento *richiesta;

    if (!c) { return NULL; }
    adb_percorso(adb, sizeof(adb));
    if (seleziona_guest) {
        if (!adb_riga(riga, sizeof(riga), adb, c->porta_adb, coda)) { return NULL; }
    } else {
        int n = snprintf(riga, sizeof(riga), "\"%s\" %s", adb, coda);
        if (n < 0 || n >= (int)sizeof(riga)) { return NULL; }
    }
    richiesta = calloc(1, sizeof(*richiesta));
    if (!richiesta) { return NULL; }
    richiesta->operazione = operazione;
    if (!CreatePipe(&richiesta->lettura, &scrittura, &sa, 0) ||
        !SetHandleInformation(richiesta->lettura, HANDLE_FLAG_INHERIT, 0)) {
        if (scrittura) { CloseHandle(scrittura); }
        adb_spegni_chiudi(richiesta);
        return NULL;
    }
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = si.hStdError = scrittura;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessA(adb, riga, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        registro_riga(REG_GUSCIO, "adb: cannot start %s client (%lu)", operazione, GetLastError());
        CloseHandle(scrittura);
        adb_spegni_chiudi(richiesta);
        return NULL;
    }
    CloseHandle(scrittura);
    CloseHandle(pi.hThread);
    richiesta->processo = pi.hProcess;
    return richiesta;
}

AdbSpegnimento *adb_spegni_avvia(const Config *c)
{
    AdbSpegnimento *richiesta = adb_cliente_avvia(c, "shell reboot -p", true, "shutdown");
    if (richiesta) {
        registro_riga(REG_GUSCIO, "shutting Android down (reboot -p); request is asynchronous");
    }
    return richiesta;
}

AdbSpegniStato adb_spegni_passo(AdbSpegnimento *richiesta)
{
    DWORD disponibili, letti, attesa, codice;
    char pezzo[128], ultima[256];
    if (!richiesta) { return ADB_SPEGNI_ERRORE; }
    if (richiesta->finito) { return richiesta->esito; }
    /* A noisy client cannot monopolize a UI tick. Never wait for pipe EOF:
     * an ADB server may inherit the write end even after this client exits. */
    for (int i = 0; i < 8; i++) {
        if (!PeekNamedPipe(richiesta->lettura, NULL, 0, NULL, &disponibili, NULL) ||
            !disponibili) { break; }
        DWORD quanti = disponibili < sizeof(pezzo)-1 ? disponibili : sizeof(pezzo)-1;
        if (!ReadFile(richiesta->lettura, pezzo, quanti, &letti, NULL) || !letti) { break; }
        size_t vecchi = strlen(richiesta->ultima);
        size_t elimina = vecchi + letti >= sizeof(richiesta->ultima) ?
                         vecchi + letti - sizeof(richiesta->ultima) + 1 : 0;
        if (elimina) {
            richiesta->uscita_troncata = true;
            memmove(richiesta->ultima, richiesta->ultima + elimina, vecchi - elimina);
            vecchi -= elimina;
        }
        memcpy(richiesta->ultima + vecchi, pezzo, letti);
        if (memchr(pezzo, '\0', letti)) { richiesta->uscita_troncata = true; }
        richiesta->ultima[vecchi + letti] = '\0';
    }
    attesa = WaitForSingleObject(richiesta->processo, 0);
    if (attesa == WAIT_TIMEOUT) { return ADB_SPEGNI_ATTESA; }
    richiesta->finito = true;
    richiesta->esito = ADB_SPEGNI_ERRORE;
    if (attesa == WAIT_OBJECT_0 && GetExitCodeProcess(richiesta->processo, &codice)) {
        richiesta->esito = codice == 0 ? ADB_SPEGNI_OK : ADB_SPEGNI_ERRORE;
        if (codice) {
            adb_ultima_riga(richiesta->ultima, ultima, sizeof(ultima));
            registro_riga(REG_GUSCIO, "adb: %s client exited with code %lu: %s", richiesta->operazione, codice, ultima);
        } else if (!strcmp(richiesta->operazione, "shutdown")) {
            registro_riga(REG_GUSCIO, "adb: shutdown request accepted; waiting for QEMU to exit");
        }
    } else {
        registro_riga(REG_GUSCIO, "adb: %s client status unavailable (%lu)", richiesta->operazione, GetLastError());
    }
    return richiesta->esito;
}

bool adb_spegni_chiudi(AdbSpegnimento *richiesta)
{
    if (!richiesta) { return true; }
    if (richiesta->processo) {
        if (WaitForSingleObject(richiesta->processo, 0) != WAIT_OBJECT_0) {
            /* Cancel before a new VM can reuse the same TCP endpoint. */
            if (!TerminateProcess(richiesta->processo, 1)) {
                registro_riga(REG_GUSCIO, "adb: cannot cancel owned %s client (%lu)", richiesta->operazione, GetLastError());
            }
            if (WaitForSingleObject(richiesta->processo, 1000) != WAIT_OBJECT_0) {
                registro_riga(REG_GUSCIO, "adb: %s client is still ending; handle retained, restart must wait", richiesta->operazione);
                return false;
            }
        }
        CloseHandle(richiesta->processo);
    }
    if (richiesta->lettura) { CloseHandle(richiesta->lettura); }
    free(richiesta);
    return true;
}

struct AdbPreparazione {
    AdbSpegnimento *cliente;
    int porta;
    int fase; /* 0=status, 1=connect, 2=retry status, 3=confirm UI */
    ULONGLONG iniziata;
    ULONGLONG conferma_dopo;
    DWORD compositore, interfaccia;
    bool annullata;
    bool finita;
    AdbProntoStato esito;
};

static AdbSpegnimento *adb_pronto_cliente(const AdbPreparazione *richiesta)
{
    Config config = {0};
    config.porta_adb = richiesta->porta;
    if (richiesta->fase == 1) {
        char coda[64];
        snprintf(coda, sizeof(coda), "connect 127.0.0.1:%d", config.porta_adb);
        return adb_cliente_avvia(&config, coda, false, "boot connect");
    }
    return adb_cliente_avvia(&config,
        "shell \"getprop sys.boot_completed; pidof surfaceflinger; pidof com.android.systemui\"",
        true, "boot interface");
}

AdbPreparazione *adb_pronto_avvia(const Config *c)
{
    if (!c) { return NULL; }
    AdbPreparazione *richiesta = calloc(1, sizeof(*richiesta));
    if (!richiesta) { return NULL; }
    richiesta->porta = c->porta_adb;
    richiesta->iniziata = GetTickCount64();
    richiesta->cliente = adb_pronto_cliente(richiesta);
    if (!richiesta->cliente) { free(richiesta); return NULL; }
    return richiesta;
}

/* The flag stays 1 even while SystemUI crashes and restarts. Both processes
 * are required across two samples: no blocking wait on the UI thread. */
static bool adb_interfaccia_pronta(const char *uscita, DWORD *compositore,
                                  DWORD *interfaccia)
{
    while (*uscita && strchr(" \t\r\n", *uscita)) { uscita++; }
    if (*uscita++ != '1') { return false; }
    while (*uscita && strchr(" \t", *uscita)) { uscita++; }
    if (*uscita == '\r') { uscita++; }
    if (*uscita++ != '\n') { return false; }
    DWORD processi[2];
    for (int i = 0; i < 2; i++) {
        /* Do not skip blank lines: a SystemUI PID cannot fill the compositor's
         * missing slot. Each command prints one line. */
        while (*uscita && strchr(" \t", *uscita)) { uscita++; }
        DWORD pid = 0;
        if (*uscita < '0' || *uscita > '9') { return false; }
        while (*uscita >= '0' && *uscita <= '9') {
            unsigned cifra = (unsigned)(*uscita++ - '0');
            if (pid > (MAXDWORD - cifra) / 10) { return false; }
            pid = pid * 10 + cifra;
        }
        if (!pid) { return false; }
        processi[i] = pid;
        while (*uscita && strchr(" \t", *uscita)) { uscita++; }
        if (*uscita == '\r') { uscita++; }
        if (*uscita == '\n') { uscita++; }
        else if (*uscita || i == 0) { return false; }
    }
    while (*uscita && strchr(" \t\r\n", *uscita)) { uscita++; }
    if (*uscita || processi[0] == processi[1]) { return false; }
    *compositore = processi[0];
    *interfaccia = processi[1];
    return true;
}

AdbProntoStato adb_pronto_passo(AdbPreparazione *richiesta)
{
    if (!richiesta) { return ADB_PRONTO_NO; }
    if (richiesta->finita) { return richiesta->esito; }
    if (richiesta->annullata || GetTickCount64() - richiesta->iniziata >= ADB_BASE_MS) {
        if (!richiesta->annullata) {
            registro_riga(REG_GUSCIO, "adb: asynchronous boot check reached its 20 s deadline; retry later");
            richiesta->annullata = true;
        }
        if (!adb_spegni_chiudi(richiesta->cliente)) { return ADB_PRONTO_ATTESA; }
        richiesta->cliente = NULL;
        richiesta->finita = true;
        return richiesta->esito = ADB_PRONTO_NO;
    }
    if (!richiesta->cliente) {
        if (GetTickCount64() < richiesta->conferma_dopo) { return ADB_PRONTO_ATTESA; }
        richiesta->cliente = adb_pronto_cliente(richiesta);
        if (!richiesta->cliente) {
            richiesta->finita = true;
            return richiesta->esito = ADB_PRONTO_NO;
        }
        return ADB_PRONTO_ATTESA;
    }
    AdbSpegniStato stato = adb_spegni_passo(richiesta->cliente);
    if (stato == ADB_SPEGNI_ATTESA) { return ADB_PRONTO_ATTESA; }
    DWORD compositore = 0, interfaccia = 0;
    bool pronto = stato == ADB_SPEGNI_OK &&
                  !richiesta->cliente->uscita_troncata &&
                  adb_interfaccia_pronta(richiesta->cliente->ultima,
                                        &compositore, &interfaccia);
    if (!adb_spegni_chiudi(richiesta->cliente)) { return ADB_PRONTO_ATTESA; }
    richiesta->cliente = NULL;
    if (richiesta->fase == 3) {
        richiesta->finita = true;
        return richiesta->esito = pronto && compositore == richiesta->compositore &&
                                 interfaccia == richiesta->interfaccia
                                 ? ADB_PRONTO_SI : ADB_PRONTO_NO;
    }
    if (pronto) {
        richiesta->compositore = compositore;
        richiesta->interfaccia = interfaccia;
        richiesta->fase = 3;
        richiesta->conferma_dopo = GetTickCount64() + 1000;
        return ADB_PRONTO_ATTESA;
    }
    if (richiesta->fase != 1 && (stato == ADB_SPEGNI_OK || richiesta->fase == 2)) {
        richiesta->finita = true;
        return richiesta->esito = pronto ? ADB_PRONTO_SI : ADB_PRONTO_NO;
    }
    if (richiesta->fase == 1 && stato != ADB_SPEGNI_OK) {
        richiesta->finita = true;
        return richiesta->esito = ADB_PRONTO_NO;
    }
    richiesta->fase++;
    richiesta->cliente = adb_pronto_cliente(richiesta);
    if (!richiesta->cliente) {
        richiesta->finita = true;
        return richiesta->esito = ADB_PRONTO_NO;
    }
    return ADB_PRONTO_ATTESA;
}

bool adb_pronto_chiudi(AdbPreparazione *richiesta)
{
    if (!richiesta) { return true; }
    richiesta->annullata = true;
    if (!adb_spegni_chiudi(richiesta->cliente)) { return false; }
    free(richiesta);
    return true;
}

AdbComando *adb_comando_avvia(const Config *c, const char *comando)
{
    char coda[1024];
    if (!c || !comando) { return NULL; }
    int n = snprintf(coda, sizeof(coda), "shell %s", comando);
    if (n < 0 || n >= (int)sizeof(coda)) { return NULL; }
    return adb_cliente_avvia(c, coda, true, "interface");
}

AdbSpegniStato adb_comando_passo(AdbComando *richiesta, char *uscita,
                               int max, bool *troncata)
{
    AdbSpegniStato stato = adb_spegni_passo(richiesta);
    if (uscita && max > 0) {
        snprintf(uscita, (size_t)max, "%s", richiesta ? richiesta->ultima : "");
    }
    if (troncata) {
        *troncata = richiesta && (richiesta->uscita_troncata ||
                    (uscita && max > 0 && strlen(richiesta->ultima) >= (size_t)max));
    }
    return stato;
}

bool adb_comando_chiudi(AdbComando *richiesta)
{
    return adb_spegni_chiudi(richiesta);
}

bool adb_risoluzione_guest(const Config *c, int *w, int *h)
{
    char uscita[256];
    const char *p;

    if (!adb_esegui(c, "wm size", uscita, sizeof(uscita))) {
        return false;
    }
    /* "Physical size: 1280x800" */
    p = strchr(uscita, ':');
    if (!p) {
        return false;
    }
    return sscanf(p + 1, "%dx%d", w, h) == 2;
}
