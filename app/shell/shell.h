/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* shell.h -- shared types and signatures of the shell.
 *
 * One header for all modules on purpose: these are a handful of files that
 * know each other, and separate headers would force chasing includes for a
 * single declaration. When a module grows enough to want its own header, split
 * it then. */
#ifndef GUSCIO_H
#define GUSCIO_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>   /* FILE, for archivio_non_ereditare */

/* variants.h is included only for VarNome, the type of Config.variante below:
 * it includes a header, not a module. variants.c stays PURE and does not know
 * shell.h (see the comment at the top of variants.h) -- anyone including this
 * file for the type asks nothing of it in return. */
#include "variants.h"

/* --- log.c -------------------------------------------------------- */

/* The three sources that write to the log. The prefix helps readers: a guest
 * line and a shell decision look too similar without it. */
typedef enum {
    REG_GUSCIO,
    REG_QEMU,
    REG_GUEST
} RegSorgente;

void registro_apri(void);
void registro_riga(RegSorgente sorgente, const char *fmt, ...);

/* Copies undelivered lines into buf, separated by "\r\n" (what Win32 EDIT
 * expects), NUL-terminated, returning bytes written. Zero if nothing new. What
 * comes out is consumed.
 *
 * If a line (including its prefix) does not fit in max and no other line has
 * been copied in this call yet, it is still CONSUMED: copy what fits truncated,
 * ending with "..." to make the cut visible, and return > 0. The caller must
 * be able to count on progress: stopping without consuming would hit the same
 * line and condition on the next call, stalling the reader forever instead of
 * merely delaying it. */
int registro_nuove(char *buf, int max);
void registro_chiudi(void);

/* --- config.c ---------------------------------------------------------- */

typedef struct {
    int vcpu;         /* 1..64   */
    int memoria;      /* MB, 1024..65536 */
    int larghezza;    /* px, 320..8192 */
    int altezza;      /* px, 320..8192 */
    int riprove;      /* 1..10   */
    int porta_adb;    /* 1024..65535, and NEVER 5554..5585 */
    /* The port the shell listens on for the shared clipboard channel.
     * Same two bans as porta_adb for the same reasons -- never 5554..5585,
     * which adb scans to discover emulators -- plus a third: never equal to
     * porta_adb, because two servers cannot listen on the same port. That
     * comparison runs AFTER reading the whole file, or the outcome would
     * depend on line order: see config.c. */
    int porta_appunti;
    char gl[16];      /* "wgl" or "angle" */
    /* Keep ST_FLUSH_WAIT when leaving a shared GL context, i.e., Mesa's stock
     * WGL frontend behavior: a flush PLUS waiting for the GPU to finish on
     * every context switch. Code default is false (do NOT wait), not a guess
     * -- switch cost is MEASURED: 257 us with the wait vs. 26-29 without,
     * main loop dropping from 69% to 37% of a second and glmark2 rising from
     * 803-856 to 1322-1463 (table in qemu/PRESTAZIONI.md, 13/08/2026, three
     * runs vs. two). The visual flicker gate -- why the wait was originally
     * added -- was run on the real window and showed nothing.
     * Applies only with gl=wgl: it is a variable of our opengl32.dll, and on
     * the ANGLE path nothing reads it. */
    bool gl_attesa_flush;
    bool audio;       /* hook: today the guest has no /dev/snd */
    /* Multiply guest resolution by display scale. Code default is false:
     * anyone who omits the key in config.txt pays nothing. No longer an
     * unknown lever: the cost at 2560x1600 (200% on this machine) is MEASURED
     * (table in qemu/PRESTAZIONI.md, repeated in the key comment in
     * runtime/bin/config.txt), and the density Android derives from EDID at
     * the raised resolution -- wrong by itself -- is corrected by densita
     * below. */
    bool scala_guest;
    /* Refresh rate announced to the guest, 0 = automatic (winq reads the panel
     * with GetDeviceCaps(VREFRESH), today's behavior), or 24..240. Reaches QEMU
     * via environment (WINQ_HZ), not command line: see the comment in vm.c
     * where it is set next to WINQ_GL. See the key comment in
     * runtime/bin/config.txt for the measurement behind shipping 120 as
     * default, and winq-window.c (winq_hz_da_annunciare) for how winq ACTUALLY
     * uses it at both places deciding refresh rate -- previously only one read
     * it. */
    int hz;
    /* Refresh rate when booting on battery, 0 = same choice as hz. Does not
     * raise a lower explicit hz and does not change while a VM is running. */
    int hz_batteria;
    /* Logical density imposed on the guest via "wm density", 0 = unchanged
     * (today's behavior). Applied ONCE by main.c as soon as Android is ready
     * (VM_PRONTO), not here: config.c does not speak adb. See the key comment
     * in runtime/bin/config.txt for the reason (EDID and the wrong density
     * following a raised resolution) and main.c for the verified fact that
     * "wm density" writes to /data and thus persists until data.img changes. */
    int densita;
    /* Which Android image boots: VAR_VANILLA (default) or VAR_GAPPS. The two
     * paths (image + data) come from variants.c's table via var_percorsi,
     * which vm.c calls instead of hardcoding names. vendor.img stays the same
     * for both variants because all project customizations -- GodziDroid name,
     * boot animation, clipboard, asound.conf, node permissions -- travel in
     * the initramfs. */
    VarNome variante;
} Config;

void config_default(Config *c);
int config_hz_effettivi(const Config *c, bool batteria);

/* Never fails: starts from defaults, applies what parses, and logs every
 * ignored line with its reason. */
void config_carica(Config *c, const char *percorso);

/* --- paths next to the executable ---------------------------------------- */

/* Builds the path of nome in the current executable's folder into dove (via
 * GetModuleFileNameA). SINGLE implementation of this logic: adb_percorso (for
 * adb.exe) and config.txt loading in main.c share it.
 *
 * WITHOUT THIS SHARING the config file shipped by the product does NOTHING:
 * images in guest/images/... expect cwd = project root (where config.txt is
 * absent if read from cwd), whereas running from runtime/bin/ reads the config
 * but misses the images. Reading config.txt and adb.exe therefore does not
 * depend on cwd at all: it uses the module path, as adb_percorso already did.
 * Twin duplication of the one already unified for adb_percorso (see its
 * comment): it survived because the two uses lived in different tasks. Do not
 * make a third copy. The cwd itself is set by the product BEFORE everything
 * else: see guscio_radice_imposta below. */
void guscio_percorso_accanto(const char *nome, char *dove, int max);

/* --- product root --------------------------------------------------------
 *
 * FINAL-REVIEW BLOCKER 3, measured by launching the shipped package with the
 * cwd Explorer sets on double-click (runtime\bin\, where the executable sits):
 * ZERO processes, no window, no QEMU, no log. Images in guest/images/...
 * resolve relative to cwd (see vm.c and log.c), and from runtime\bin\ those
 * folders do not exist: the product exited silently.
 *
 * THE FIX: the product picks its own cwd BEFORE reading or writing any
 * relative path. guscio_radice_calcola and guscio_radice_verifica are the PURE
 * part -- no Win32, just strings and (for verification) one disk check --
 * testable without moving a real executable around. guscio_radice_imposta is
 * the sole production caller: it reads the real executable via
 * GetModuleFileNameA and, if verification passes, calls SetCurrentDirectoryA. */

/* Computes the product ROOT into radice from eseguibile, the full path of an
 * executable living at <root>\runtime\bin\something.exe: its folder is one
 * level below "runtime\bin", so root is two levels above that folder -- three
 * trims at the last backslash total, counting the one dropping the filename.
 * Pure function, does not touch disk.
 *
 * Returns false (radice untouched) if eseguibile lacks at least three
 * backslashes: only happens with a degenerate path from GetModuleFileNameA,
 * where there is no root to compute, not just verify later. */
bool guscio_radice_calcola(const char *eseguibile, char *radice, int max);

/* Verifies radice really IS the product root by checking for
 * runtime\bin\config.txt inside it -- the file the release package always
 * ships (see .gitignore) and no other folder can have by accident. ALWAYS
 * writes the checked path into provato, verified or not: it goes into the
 * message on failure, because a warning that does not name what it looked for
 * is worth no more than the silence it replaces. */
bool guscio_radice_verifica(const char *radice, char *provato, int max);

/* Impure orchestration and SOLE production caller of the two pure functions
 * above: gets the real executable from GetModuleFileNameA, computes and
 * verifies root, and if verification passes sets it as cwd via
 * SetCurrentDirectoryA. ALWAYS writes the computed root into radice (verified
 * or not) and the checked path into provato so the caller formats the message
 * -- success or failure -- without repeating the calculation. Returns the
 * verification outcome.
 *
 * MUST run BEFORE registro_apri(): it opens guest/logs/shell.log with a
 * RELATIVE path (see REG_FILE_DEFAULT in log.c), and if cwd changed later,
 * the log would be written to the wrong place -- the same "log silently fails
 * to open" symptom already documented there, inverted: here the log would open
 * in a silent place. */
bool guscio_radice_imposta(char *radice, int max_radice, char *provato,
                           int max_provato);

/* --- adb.c --------------------------------------------------------------- */

/* Runs "adb shell <comando>" and captures stdout into uscita (NUL-terminated).
 * Returns true if adb exits 0. uscita may be NULL if unneeded. */
bool adb_esegui(const Config *c, const char *comando, char *uscita, int max);

/* adb's command line, in one place and without executing anything: the
 * testable part. Returns length written, 0 if it does not fit -- leaving dest
 * empty, because a truncated line is a DIFFERENT command, not a missing one. */
int adb_riga(char *dest, int max, const char *adb, int porta, const char *coda);

/* Copies the last non-empty line of uscita into dest, without trailing \r.
 * That is where adb prints "Success" or "Failure [...]": the rest is noise.
 * Returns length copied, 0 if nothing to show.
 *
 * Looks at OUTPUT, not exit code, because adb install exits 0 even when it
 * prints Failure. Used to live in apk.c as apk_ultima_riga, a lying name: it
 * reads adb output and push needs the exact same thing. */
int adb_ultima_riga(const char *uscita, char *dest, int max);

/* How long to grant a transfer of byte bytes across file files, in ms.
 *
 * Not an idle timeout, and not by choice: adb does NOT print progress on a
 * redirected pipe -- measured on 04/08/2026, 600 MB with seven seconds of
 * silent pipe, and the only flag (-q) suppresses progress instead of enabling
 * it. See app/misure/pf-misure-preliminari.md. So time scales with WORK rather
 * than watching progress.
 *
 * TWO terms; the second was added after a measurement disproved v1: bytes
 * alone are not enough, because a folder of small files costs time per FILE
 * (~6.9 ms each measured) and almost zero bytes. With bytes alone, a folder at
 * the 2000-file cap would get 20 s against ~14 needed -- a margin broken on
 * the first slower machine. PURE, because it is the only part of this
 * mechanism you can get wrong. */
unsigned adb_scadenza_trasferimento(long long byte, int file);

/* Like adb_esegui_grezzo but with a CALLER-provided timeout in ms.
 *
 * Used by push and install: a large APK blows past the 20 s absolute cap and
 * used to be killed mid-install, so this also fixes a latent drag-and-drop APK
 * bug. Must be called from a THREAD: a long timeout on the window thread would
 * freeze it for the whole duration. */
bool adb_esegui_a_lungo(const Config *c, const char *coda, char *uscita,
                        int max, unsigned scadenza_ms);

/* Runs adb WITHOUT leading "shell". For non-shell commands -- "install" is the
 * first -- and adb_esegui builds on it. */
bool adb_esegui_grezzo(const Config *c, const char *coda, char *uscita, int max);

/* true when the guest has sys.boot_completed=1. AUTHORITATIVE source: the
 * regex on the serial log is an inference over a text file. */
bool adb_pronto(const Config *c);

/* Sends a key. keycode is an Android name, e.g., "KEYCODE_HOME". MEASURED:
 * this path works, whereas real hardware keys sent via the QEMU monitor reach
 * the kernel and Android ignores them. */
bool adb_keyevent(const Config *c, const char *keycode);

/* Builds adb.exe's path next to the current executable into dove. Thin wrapper
 * over guscio_percorso_accanto (above): adb_esegui/adb_collega and
 * vm_verifica_file share it so there are no two copies that can diverge
 * silently (Task 3 review already found two, and they differed). */
void adb_percorso(char *dove, int max);

/* Shuts Android down cleanly. MEASURED: serial ends with "reboot: Power down"
 * and QEMU exits on its own in 7 s. */
bool adb_spegni(const Config *c);

/* Nonblocking shutdown client; poll from the VM timer and always close it.
 * Closing cancels only this owned client, never the shared ADB server. */
typedef struct AdbCliente AdbSpegnimento;
typedef enum {
    ADB_SPEGNI_ATTESA,
    ADB_SPEGNI_OK,
    ADB_SPEGNI_ERRORE
} AdbSpegniStato;
AdbSpegnimento *adb_spegni_avvia(const Config *c);
AdbSpegniStato adb_spegni_passo(AdbSpegnimento *richiesta);
/* False retains ownership: cancellation has not completed yet. */
bool adb_spegni_chiudi(AdbSpegnimento *richiesta);

/* Asynchronous check: boot completed and unchanged compositor/SystemUI PIDs
 * across two samples at least one second apart. Connects and retries if
 * needed. Total deadline 20 seconds; does not treat serial as proof of health. */
typedef struct AdbPreparazione AdbPreparazione;
typedef enum { ADB_PRONTO_ATTESA, ADB_PRONTO_SI, ADB_PRONTO_NO } AdbProntoStato;
AdbPreparazione *adb_pronto_avvia(const Config *c);
AdbProntoStato adb_pronto_passo(AdbPreparazione *richiesta);
/* False retains ownership until cancellation actually completes. */
bool adb_pronto_chiudi(AdbPreparazione *richiesta);

typedef struct AdbCliente AdbComando;
AdbComando *adb_comando_avvia(const Config *c, const char *comando);
AdbSpegniStato adb_comando_passo(AdbComando *richiesta, char *uscita,
                               int max, bool *troncata);
bool adb_comando_chiudi(AdbComando *richiesta);

/* UI-thread-only FIFO; VM lifetime cancels it before shutdown or restart. */
typedef enum {
    COMANDO_POWER, COMANDO_VOL_SU, COMANDO_VOL_GIU, COMANDO_HOME,
    COMANDO_BACK, COMANDO_RECENTI, COMANDO_RUOTA, COMANDO_DENSITA,
    COMANDO_SINCRONIZZA_ROTAZIONE
} ComandoUi;
bool comandi_accoda(const Config *c, ComandoUi tipo, int valore);
void comandi_passo(void);
void comandi_schermo_callback(void (*callback)(int, int));
void comandi_rotazione_callback(void (*callback)(int, int, unsigned));
bool comandi_annulla(void);
bool comandi_in_corso(void);
/* VM timer fallback retries retained cancellation without dispatching commands. */
void comandi_pulizia(void);

/* Reads the resolution the guest thinks it has from "wm size". Used to verify
 * that a rotation took effect. */
bool adb_risoluzione_guest(const Config *c, int *w, int *h);

/* --- vm.c -------------------------------------------------------------- */

/* Writes QEMU's arguments into buf without the executable name, returning
 * bytes written (0 if they do not fit). */
int vm_argomenti(const Config *c, char *buf, int max);

/* Verifies that all required files exist. If one is missing, writes its path
 * into mancante and returns false. */
bool vm_verifica_file(const Config *c, char *mancante, int max);

/* Returns the indice-th path in the required files list FOR THE GIVEN VARIANT,
 * or NULL past the end. SINGLE source of truth for that list: vm_verifica_file
 * calls it instead of walking an array directly, and tests use it to check
 * agreement with vm_argomenti. The last two entries are the system and data
 * images OF THE GIVEN VARIANT, fetched via var_percorsi -- the SAME function
 * vm_argomenti calls to pick what QEMU gets -- so the two lists cannot
 * diverge as happened when the array was hardcoded to vanilla. */
const char *vm_file_necessario(VarNome variante, int indice);

/* --- vm.c, lifecycle --------------------------------------------------- */

typedef enum {
    VM_PREPARA,
    VM_AVVIA,
    VM_ATTESA_KERNEL,
    VM_ATTESA_ANDROID,
    VM_PRONTO,
    VM_SPEGNIMENTO,
    VM_USCITO,        /* exited because WE ASKED: the shell closes */
    VM_MORTA,         /* exited ON ITS OWN: the shell stays open with the log */
    VM_FALLITA
} VmStato;

void vm_apri(const Config *c);

/* Advances the state machine. Call every 500 ms from a timer: no step blocks,
 * because the shell must stay responsive while the guest boots. */
VmStato vm_passo(void);
VmStato vm_stato(void);
bool vm_viva(void);
void vm_avvia_spegnimento(void);
void vm_chiudi(void);

/* What to do when the user closes the Android window, based on current VM
 * state. */
typedef enum {
    CHIUSURA_SPEGNI,   /* start clean shutdown (adb reboot -p) */
    CHIUSURA_ATTENDI,  /* shutdown already running: do nothing */
    CHIUSURA_DURA      /* no clean shutdown possible: kill */
} AzioneChiusura;

/* Decides the action. EXTRACTED from main.c on purpose: it used to be a
 * two-branch inline "if" in the WM_APP+1 handler that no test could reach. It
 * is the decision behind the Critical Blocker "closing twice cuts power to the
 * guest": a second click during VM_SPEGNIMENTO fell into the same hard-exit
 * branch as before, killing QEMU mid reboot -p on cache=writeback data.img.
 * See vm.c for the rationale of every single state. */
AzioneChiusura vm_azione_chiusura(VmStato s);

/* How many serial lines arrived since the previous two-minute report while
 * waiting for sys.boot_completed. `dette` is the total at the last report, -1
 * if none has been logged yet.
 *
 * EXTRACTED for the same reason as vm_azione_chiusura: it used to be a
 * subtraction inside the state handler that no test could reach. It decides
 * between two opposite messages -- "alive and slow" vs. "boot stalled" -- and
 * getting it wrong already cost us: the old single message sent people looking
 * for where a progressing boot had stalled, 51 times in a row, on a session
 * that then succeeded. */
int vm_righe_nuove(int totali, int dette);

/* --- window.c -------------------------------------------------------- */

#include <windows.h>

bool finestra_apri(const Config *c);

/* Call from the timer: flushes new log lines into the panel. */
void finestra_passo(void);
HWND finestra_handle(void);
void finestra_schermo(int width, int height);
/* Tab/Shift+Tab and Enter: shell controls only, before dispatch. */
bool finestra_tastiera(const MSG *msg);
void finestra_fase(const char *nome, const char *esito);
void finestra_avviso(const char *text,bool capturing);
void finestra_bottoni(bool attivi);
void finestra_bottone_variante(bool attivo);

/* Updates ONLY the "Keys" button label (Keys / Keys On). The on/off state
 * lives in main.c and nowhere else (see the comment on ID_HOTKEY_TASTI in
 * main.c): this only writes the text main.c already chose, same principle as
 * finestra_fase, which receives the decided outcome instead of computing it. */
void finestra_bottone_tasti(bool accesa);

/* SHELL MESSAGES (WM_APP+1 close, WM_APP+2 buttons, the three GUSCIO_MSG_*
 * below) and who handles them: main.c registers its handler here, and
 * fin_wndproc calls it.
 *
 * WHY WATCHING THEM IN THE MESSAGE LOOP (where they used to be) IS NOT
 * ENOUGH. They are POSTED TO A WINDOW: main()'s loop saw them because it
 * checked msg.message before DispatchMessage, but that loop is not the only
 * one pumping. Every MessageBoxA and TrackPopupMenu runs its OWN loop inside
 * USER32, which knows nothing about that check: it just hands them to
 * fin_wndproc, where they fell into DefWindowProcA and VANISHED.
 *
 * WHAT BROKE, and not theoretically: WM_QUERYENDSESSION arrives even at a
 * window disabled by a modal, posts WM_APP+1, and that WM_APP+1 was dropped
 * -- during a WINDOWS SHUTDOWN the VM's clean shutdown never started, and
 * Android died from power loss with cache=writeback data.img mounted. Same
 * fate for WM_CLOSE from Task Manager and GUSCIO_MSG_VARIANTE_PRONTA arriving
 * while the user viewed a confirmation. The loss window opened when the
 * variant-switch confirmation moved onto the window thread: before, the modal
 * ran elsewhere and main()'s loop kept pumping.
 *
 * Dispatching them from wndproc makes them immune: ALL loops call wndproc,
 * nested ones included. */
typedef void (*FinMsgGuscio)(UINT msg, WPARAM wp, LPARAM lp);
void finestra_messaggi_guscio(FinMsgGuscio f);

/* Button IDs, also used by main.c for wiring. */
#define ID_POWER    1001
#define ID_VOL_SU   1002
#define ID_VOL_GIU  1003
#define ID_HOME     1004
#define ID_BACK     1005
#define ID_RECENTI  1006
#define ID_RUOTA    1007
#define ID_TASTI    1008
#define ID_VARIANTE 1009
#define ID_DATI     1010
#define ID_SETTINGS 1011
#define ID_APPS 1014
#define ID_EXPORT 1015
#define ID_UPDATES 1016
#define ID_SCREENSHOT 1012
#define ID_OPEN_SHOTS 1013

/* --- pipe.c -------------------------------------------------------------- */

/* Test A1: async UI intents and session bound to the QEMU process. */
bool sessione_avvia(HWND parent);
void sessione_qemu(DWORD pid);
void sessione_area(int width, int height);
void sessione_focus(bool active);
bool sessione_ferma(void);

bool tubo_risoluzione(int w, int h);
bool tubo_risoluzione_ruotata(int w, int h, unsigned rotazione);

/* The three keymap functions, modeled on tubo_risoluzione: open the pipe,
 * write a command, close. Failures (missing or busy pipe) are already
 * diagnosed inside pipe.c: callers see only true/false and decide whether to
 * update their state.
 *
 * tubo_mappa_impara sends "mappa impara %s %s\n" with TYPE ("touch" or
 * "joystick") AND path, NOT path alone: this task's plan said
 * "mappa impara <percorso>", but sending that to the live product answered
 * `comando "mappa impara" malformato` -- winq expects the type before the
 * path, because without it it cannot tell whether to expect one key plus a
 * click (touch) or two clicks (joystick). path is everything after the first
 * space following type and is not split on whitespace, since it may contain
 * spaces. */
bool tubo_mappa_carica(const char *percorso);
bool tubo_mappa_spegni(void);
bool tubo_mappa_impara(const char *tipo, const char *percorso);

/* --- dpi.c --------------------------------------------------------------- */

/* Declares to the OS that this process is DPI-aware. MUST BE CALLED AS THE
 * FIRST STATEMENT OF main(), before any window: the declaration is NOT
 * retroactive on an already-created window, so "early" is not enough --
 * "first" is required. */
void dpi_dichiara(void);

/* A line saying what was declared, to log AFTER registro_apri(). Exists
 * because dpi_dichiara() runs before the log exists, and a silently failed
 * declaration would be indistinguishable from a successful one: the symptom
 * (blurry window) is identical to before. Never NULL. */
const char *dpi_esito(void);

/* Window DPI. Returns 96 -- Win32's reference -- when unknown, so callers do
 * not need a separate case. */
UINT dpi_di_finestra(HWND h);

/* Primary screen DPI. Used where no window exists yet, as in --argomenti and
 * --config modes, which open none. Returns 96 when unknown. */
UINT dpi_di_sistema(void);

/* Scales a pixel value from 96 DPI to the given DPI, rounding to nearest.
 * PURE function, and the only part of dpi.c unit-tested: the rest is Win32
 * verified externally with qemu/scripts/verifica-dpi.ps1. A dpi of 0 is
 * treated as 96, or every control would come out zero-sized. */
int dpi_scala(int valore, UINT dpi);

/* Multiplies c's width and height by the scale if c->scala_guest is on. PURE
 * function -- DPI is passed in rather than read -- so it is testable without
 * opening a window. Rejects the ENTIRE upscale if either side would exceed
 * 8192, the same cap config_carica imposes on both keys: clamping only one side
 * would change the guest's aspect ratio. Logs both what it did and what it
 * refused. */
void dpi_applica_scala_guest(Config *c, UINT dpi);

/* Framebuffer geometry to ask QEMU for, given a target ORIENTATION.
 *
 * WHY SWAPPING w AND h IS NOT ENOUGH (the bug this closes): rotation used to
 * say "swap what wm size reports", and wm size in this QEMU NEVER CHANGES.
 * MEASURED on 04/08/2026 in the product log -- three presses, three times the
 * same target (2560x1600 -> 1600x2560) while orientation toggled properly.
 * Effect: after the first press the framebuffer stayed portrait forever, and
 * when Android went back to landscape content ended up scaled inside bands.
 *
 * Here the target depends ONLY on orientation: landscape = long side wide,
 * portrait = short side wide, whatever the starting orientation. w and h only
 * supply the two DIMENSIONS, not the decision. Invalid geometry (<= 0) zeroes
 * the target, because sending QEMU an absurd resolution is worse than sending
 * nothing. */
void dpi_ruota(int w, int h, bool verso_orizzontale, int *bw, int *bh);

/* --- archive.c: preserve evidence from the previous run ----------------- */

/* How many archives are kept for each of the two files. Ten because the bug
 * that made this module necessary (system_server dying) happened three times in
 * four days: ten boots cover the window where the next occurrence is likely,
 * without growing the folder forever. Setting the cap to 0 disables archiving
 * and restores pre-module behavior. */
#define ARCH_QUANTI 10

/* Folder where they go, next to the logs it archives. */
#define ARCH_CARTELLA "guest/logs/archive"

/* "<cartella>\<prefisso>-YYYYMMDD-hhmmss.log", zero-padded so alphabetical
 * order equals chronological order: pruning deletes the first entries, and
 * without leading zeros "9" would sort after "10". Time arrives as a parameter
 * instead of being read here, keeping the name PURE and testable with a known
 * timestamp instead of changing every second. Returns 0 and clears dest if it
 * does not fit. */
int archivio_nome(char *dest, int max, const char *cartella,
                  const char *prefisso, const SYSTEMTIME *ora);

/* Moves `percorso` into `cartella` under a dated name, then deletes the oldest
 * until at most `quanti` remain.
 *
 * true = previous file was preserved. false = nothing to preserve (first
 * launch), or could not preserve -- in which case the active file is still
 * DELETED, because a file surviving startup is the "two-hour-old
 * boot_completed" trap vm.c avoids by construction: losing evidence is less
 * bad than reading stale data as fresh. */
bool archivio_ruota(const char *percorso, const char *cartella,
                    const char *prefisso, int quanti, const SYSTEMTIME *ora);

/* Strips inheritability from an already-open file. Call RIGHT AFTER fopen on
 * every file the shell keeps open long-term.
 *
 * WHY IT EXISTS, and not out of zeal. The shell launches QEMU (vm.c) and adb
 * (adb.c) with bInheritHandles = TRUE because both need a pipe passed. On
 * Windows that flag is ALL OR NOTHING: the child inherits a copy of EVERY
 * inheritable handle the parent holds at that moment, and fopen handles are
 * born inheritable.
 *
 * MEASURED: this same failure class showed up three times in one single day:
 *  - the clipboard socket leaked into QEMU, and after the shell died netstat
 *    showed the port listening under a dead PID;
 *  - guest/logs/serial.log leaked into ADB, which is worse because the adb
 *    server detaches and outlives the shell: the next session could neither
 *    rotate nor delete that file. Proven by killing only the leftover adb.exe
 *    (started 16 minutes earlier by the previous session): the file became
 *    movable immediately;
 *  - the same applies to the shell log, kept open for the whole session.
 *
 * The symptom never resembles the cause: you see an unmovable file or a busy
 * port, and go hunting the wrong process. */
void archivio_non_ereditare(FILE *f);

/* --- apk.c: installing a dropped APK ------------------------------------ */

/* True if the name ends in ".apk", case-insensitively (Windows is
 * case-insensitive). Checks ONLY the name: adb discovers whether the file
 * exists, and checking here too would be a second truth to keep in sync. */
bool apk_e_apk(const char *percorso);

/* Builds "install -r \"<percorso>\"". Returns length, 0 if it does not fit
 * (leaving dest empty). No escaping: a Windows path cannot contain a double
 * quote. */
int apk_comando(char *dest, int max, const char *percorso);

/* --- drop.c: drag-and-drop orchestration -------------------------------- */

/* Entries dropped at once. Sixteen, same as APKs: beyond that, the entire drop
 * is refused instead of processing part and ignoring the rest. */
#define RIL_MAX_VOCI   16

/* Files inside dropped folders.
 *
 * Counting runs inside wndproc -- needed to announce "214 files, 1.3 GB" in
 * the dialog -- so a huge tree would freeze the window while it tries to say
 * what it is about to do. MEASURED on 04/08/2026 (test-rilascio, which prints
 * elapsed time): two thousand files walked in 0.5 ms, vs. the 500 ms window
 * tick and 5 ms input pump. Three orders of magnitude of margin.
 *
 * Measurement caveat: the tree was created by the test a moment earlier, so
 * NTFS metadata was warm. On a cold tree or network share it would cost more
 * -- the cap still stops it. */
#define RIL_MAX_ALBERO 2000

/* Warning the dialog ALWAYS carries when copying files.
 *
 * Says "removed" instead of "replaced" for a reason MEASURED on 04/08/2026: a
 * file had been copied (44 bytes, verified), the second attempt with the same
 * name failed with "remote couldn't create file", and NOTHING remained in the
 * guest -- neither new nor old. adb opens the remote file before knowing
 * whether it will succeed, so promising "will be replaced" describes only the
 * happy path. Replacing succeeds normally (tested several times), but whoever
 * confirms must know the previous file is lost either way.
 *
 * Checking collisions beforehand would cost an adb call inside the UI path,
 * blocking the window until its timeout: state it instead of checking. */
#define RIL_AVVISO "An existing file with the same name is removed. If copying " \
                   "fails, the removed file cannot be recovered."

typedef struct {
    int voci_apk;
    int voci_file;                     /* single files + folders */
    int file_totali;                   /* after walking trees */
    long long byte;                    /* sum, shown in the dialog */
    char apk[RIL_MAX_VOCI][MAX_PATH];
    char file[RIL_MAX_VOCI][MAX_PATH];
    /* Per-entry size, not just the sum: adb timeout is computed per transfer,
     * and using the total for each would grant a 1 MB file the time of the
     * whole drop. The total is for the dialog, these for timeouts: two uses,
     * two numbers. */
    long long byte_apk[RIL_MAX_VOCI];
    long long byte_file[RIL_MAX_VOCI];
    /* Files in each entry: 1 for a file, tree count for a folder. Used for the
     * timeout together with bytes, because a folder of small files costs time
     * per FILE and almost zero bytes -- measured. */
    int file_voce[RIL_MAX_VOCI];
} Piano;

/* True if the drop must be refused WHOLE. Boundaries are tested, not a
 * mid-range value: that mistake was already made on the adb port ban. */
bool rilascio_tetto_superato(int voci, int file_totali);

/* Human-readable size: "1.3 GB", "740 MB", "980 bytes". One decimal digit
 * only: readers need to judge whether it is big, not do math. */
int  rilascio_taglia(char *dest, int max, long long byte);

/* Dialog text. PURE, so singulars, plurals, and numbers are testable without
 * opening a window. Returns 0 (empty dest) if there is nothing to ask: a
 * dialog asking permission to do nothing is not shown. */
int  rilascio_messaggio(char *dest, int max, const Piano *p);

/* Three traversal outcomes, three because "counted all" and "count is
 * unreliable" have different consequences: the first proceeds, the second
 * must refuse the drop. A bool would merge them, which v1 did. */
typedef enum {
    RIL_ALBERO_COMPLETO,   /* every file in the tree was counted */
    RIL_ALBERO_TETTO,      /* stopped: over the cap, drop is refused */
    RIL_ALBERO_INCERTO     /* count is NOT reliable: see below */
} RilAlbero;

/* Recursively walks a folder summing files and bytes.
 *
 * RIL_ALBERO_TETTO: stopped because past the cap the drop is refused anyway,
 * and counting further would waste wndproc time.
 *
 * RIL_ALBERO_INCERTO: folder could not be read, tree deeper than
 * RIL_PROFONDITA, or a path exceeded MAX_PATH. WHY IT MATTERS, and why it is
 * not "zero files": `adb push` recurses on its own and does NOT know our
 * limits, so it would copy more than we counted -- and a small count computes
 * too short a timeout (killing a healthy transfer) and a dialog promising less
 * than it does. Callers must refuse, not proceed.
 *
 * Links (reparse points) are skipped, because a junction pointing to an
 * ancestor would recurse forever; every skip is logged, because what
 * `adb push` does with a reparse point is UNMEASURED and the count could
 * under-report that way too. */
RilAlbero rilascio_percorri(const wchar_t *cartella, int tetto,
                            int *file, long long *byte);

/* Classifies a drop and measures trees. No UI, no adb.
 *
 * Caller allocates Piano: ~8.6 KB, fits on wndproc's stack without malloc.
 * false = nothing to do (no valid entries, or WHOLE drop refused for hitting a
 * cap): the reason is already logged, so the caller must not add a second line. */
bool rilascio_prepara(HDROP h, Piano *p);

/* Executes: install first, push after, on a thread, one at a time.
 *
 * State ARRIVES as a parameter instead of calling vm_stato(): this module does
 * not depend on vm.c, the guard is tested without linking the state machine,
 * and the module stays "told what state we are in" rather than "goes looking".
 * window.c calls it, and already knows the state. */
bool rilascio_avvia(const Config *c, const Piano *p, VmStato stato);

/* --- file.c: copying a dropped file into the guest ---------------------- */

/* True if the name survives conversion to this machine's ANSI codepage without
 * substitutions.
 *
 * Needed because the whole shell uses ...A APIs: an accented name passes (on
 * 1252 it has its own bytes and Windows converts it back to UTF-16 for the
 * child), Cyrillic or emoji does not -- DragQueryFileA returns it already
 * mangled. Better to skip that entry and say so than copy it under a
 * different name than the user sees. */
bool file_nome_trasportabile(const wchar_t *nome);

/* Builds "push \"<percorso>\" \"/sdcard/Download/\"". Returns length, 0 if it
 * does not fit (dest left empty).
 *
 * The target's trailing slash is not cosmetic: without it, adb creates a FILE
 * named Download when the folder does not exist. */
int file_comando_push(char *dest, int max, const char *percorso);

/* --- data.c: creating empty /data when missing -------------------------- */

/* The "tar.exe" command to extract archivio into cartella_temp.
 *
 * PURE, and the part that fails silently: quotes around both paths are not
 * ornament; both the archive (inside "runtime\") and the temp folder (next to
 * percorso_dati, see dati_cartella_temp) may contain spaces. Returns length
 * written, 0 if it does not fit (dest left empty) -- a truncated command is a
 * DIFFERENT command, not a missing one. */
int dati_comando_estrai(char *dest, int max, const char *archivio,
                        const char *cartella_temp);

/* Builds in dest the temp folder where the archive is extracted, NEXT TO
 * percorso_dati (same parent folder) -- NEVER under %TEMP%.
 *
 * WHY NOT %TEMP%, naming the bug this closes: the product folder can live on
 * a DIFFERENT volume than %TEMP%, because installers can choose another drive
 * and nothing forbids it. Extracting there and moving onto percorso_dati with
 * MoveFileA across volumes is not a rename: it is a 4 GiB COPY followed by
 * delete, taking whole seconds. A forced shutdown or crash mid-copy leaves a
 * TRUNCATED data.img already at the final path -- and dati_crea_se_manca's
 * guard (GetFileAttributesA on the destination) is a plain EXISTENCE check:
 * that mutilated file would be trusted as "already fine" FOREVER, never
 * retried, and the initramfs would mount it just to boot.
 *
 * Extracting in the SAME folder as percorso_dati guarantees both paths share a
 * volume by construction (no need to ask Windows), and MoveFileA stays an
 * atomic filesystem rename: either the full file lands at the final path or it
 * does not land at all. The bug above can no longer exist.
 *
 * PURE -- no Win32 calls, string building only -- testable without touching
 * disk. Returns length written, 0 if it does not fit (dest left empty), same
 * principle as dati_comando_estrai. */
int dati_cartella_temp(char *dest, int max, const char *percorso_dati);

/* True if a failed move's Win32 error (MoveFileA/MoveFileExA) may be
 * TRANSIENT -- the kind an antivirus or indexer causes by briefly holding a
 * freshly written file, hence worth retrying instead of giving up right away:
 * ERROR_ACCESS_DENIED (5) and ERROR_SHARING_VIOLATION (32). See
 * dati_sposta_con_riprova below for the live-product measurement justifying
 * the list.
 *
 * PURE -- no Win32 calls, just a comparison -- and the only decision in this
 * scheme that could fail silently without a test: the rest touches real disk
 * and is verified manually. */
bool dati_sposta_errore_e_transitorio(DWORD errore);

/* Moves origine onto destinazione with MoveFileExA(flag_move), retrying up to
 * five EXTRA times (six attempts total) when the error matches
 * dati_sposta_errore_e_transitorio, with growing delays of 200, 400, 800,
 * 1600, and 3200 ms between attempts -- a bit over six seconds total. Any
 * other error exits on the first attempt without waiting on a failure time
 * cannot fix.
 *
 * THIS IS NOT A HYPOTHESIS. On the live product, after downloading and
 * verifying 1.17 GB of GAPPS (...system.zip), extraction succeeded yet this
 * same MoveFileExA failed with ERROR_ACCESS_DENIED (5) moving system.img to
 * its final destination -- which was NOT read-only (attributes: Archive only).
 * Measuring the lock on that file at intervals after boot: LOCKED at 3 s
 * (while hashed at startup), FREE at 15 s and 45 s -- at steady state nobody
 * holds it. Retrying the exact same switch BY HAND a few minutes later --
 * without re-downloading, since the verified archive stayed on disk --
 * SUCCEEDED. Most likely culprit: antivirus waking up on 2.6 GB just written;
 * we do not control that, but a Windows sharing conflict IS transient by
 * nature, and retrying is the right way to handle it -- throwing away 1.17 GB
 * downloaded and verified on the first "no" IS the bug, not the lock itself.
 *
 * fase enters every log line written here ("image" for
 * variante_estrai_immagine, "/data" for dati_crea_se_manca): so two moves
 * retrying at the same time never leave indistinguishable lines.
 *
 * true on the first succeeding attempt, logging ONLY if it was not the first
 * (says which attempt): the common case -- instant success -- must not cost
 * an extra log line per move. Every failed-and-retried attempt logs BEFORE
 * sleeping, so the log itself shows how many attempts and delays happened
 * instead of forcing deduction.
 *
 * false if even the last attempt fails: *ultimo_errore gets THAT last
 * attempt's Win32 code, *tentativi_fatti gets total attempts made. Builds no
 * user-facing message: the caller does, knowing origine and destinazione and
 * what they mean (a system image or /data, whether a downloaded archive stays
 * on disk) -- this function knows only the move mechanics. */
bool dati_sposta_con_riprova(const char *origine, const char *destinazione,
                             DWORD flag_move, const char *fase,
                             DWORD *ultimo_errore, int *tentativi_fatti);

/* Creates percorso_dati by extracting archivio if percorso_dati does not yet
 * exist.
 *
 * If the file already exists (common case, and every restart after the first),
 * does NOTHING and returns true without touching disk beyond that check:
 * *creato, if non-NULL, stays false. If missing, searches PATH for "tar.exe"
 * -- shipped with Windows 11 -- extracts archivio into a temp folder NEXT TO
 * percorso_dati (see dati_cartella_temp for why not %TEMP%; tar.exe -xf does
 * not let you choose the output filename anyway, so direct extraction onto
 * percorso_dati is impossible) and moves the resulting "data.img" onto
 * percorso_dati WITH dati_sposta_con_riprova (same transient sharing-conflict
 * risk as the system image, on a 4 GiB file rather than 1.6-2.6 GB), setting
 * *creato to true. The temp folder is deleted both on success and on every
 * failure after its creation, so a failed attempt does not abandon 4 GiB on
 * disk.
 *
 * false with errore filled on every failure: missing tar.exe (named directly
 * alongside Windows 11, rather than a process error explaining nothing), temp
 * folder uncreatable (with Windows' reason, distinct from "already exists"
 * which is fine), tar.exe launch or exit code, final move. */
bool dati_crea_se_manca(const char *archivio, const char *percorso_dati,
                        bool *creato, char *errore, size_t errore_n);

/* --- clipboard.c: shared clipboard with the guest ----------------------- */

/* THESE THREE MESSAGES are named, while WM_APP+1 (close) and WM_APP+2
 * (buttons) are bare numbers where they are sent and consumed. Not a matter of
 * taste: those two go from window.c to main.c, two files opened together;
 * these come from a THREAD (clipboard server, variant downloader), and a bare
 * "WM_APP + 4" scattered across two distant files is the exact number someone
 * later reuses for another message -- pasting text when a button is pressed. */
#define GUSCIO_MSG_APPUNTI_HOST   (WM_APP + 3)   /* fin_wndproc -> main.c */
#define GUSCIO_MSG_APPUNTI_GUEST  (WM_APP + 4)   /* server thread -> main.c */
/* Variant switch is ready to apply (downloaded, extracted, verified, written
 * to variants.txt). Lives HERE rather than inside main.c because window.c
 * knows it now too: fin_wndproc delivers it, see finestra_messaggi_guscio. */
#define GUSCIO_MSG_VARIANTE_PRONTA (WM_APP + 5)  /* variant thread -> main.c */

/* Starts listening on 127.0.0.1:porta and launches the server thread.
 *
 * false = shared clipboard will not work, reason already logged. NOT a reason
 * to abort shell startup: it is an extra feature, and its absence touches
 * nothing else. Call AFTER finestra_apri: the thread delivers received data
 * to the window, and without a window there is nowhere to deliver it. */
bool appunti_avvia(int porta);

/* Stops the thread and closes everything. Call BEFORE registro_chiudi: the
 * thread writes to the log, and closing it underneath would write to a closed
 * FILE.
 *
 * false = wait TIMED OUT and the thread is still alive. Caller must then skip
 * registro_chiudi: that thread may be inside registro_riga past the
 * "if (!reg_aperto) return;" check outside the lock, and destroying the
 * critical section underneath is undefined behavior. The log flushes every
 * line, so skipping close loses nothing. Same shape and reason in
 * variante_ferma (main.c). */
bool appunti_ferma(void);

/* Windows clipboard changed: call on the window thread when
 * GUSCIO_MSG_APPUNTI_HOST arrives. Reads, converts to UTF-8, and hands text to
 * the server thread -- which sends it on the next turn, because a slow send on
 * the window thread would freeze the log panel.
 *
 * Non-text formats are SILENTLY ignored (happens on every image copy); a
 * missing guest costs one log line and nothing else. */
void appunti_host_cambiati(void);

/* Text arrived from the guest: call on the window thread when
 * GUSCIO_MSG_APPUNTI_GUEST arrives, posted by the server thread precisely
 * because SetClipboardData requires the window-owning thread.
 *
 * FOURTH function beyond the plan's three, because the other three were not
 * enough: guest -> Windows must cross the two threads, and the jump needs a
 * landing spot in main.c -- just like WM_APP+2 for buttons. The alternative
 * (a hidden window private to this module) would avoid the line in main.c by
 * adding a second wndproc to the shell: more code for less visible wiring. */
void appunti_guest_arrivato(void);

/* Thread and lock NO LONGER live here: they moved to drop.c, where ONE lock
 * covers install and push together. Two parallel adb runs against the same
 * device give a confusing error instead of a clear one, and with two separate
 * locks that case would have been reachable. APK_MAX_FILE became RIL_MAX_VOCI,
 * because the limit belongs to drops rather than APKs. */

/* --- Windows hypervisor -------------------------------------------------
 *
 * QEMU runs with -accel whpx. If the "Windows Hypervisor Platform" feature is
 * not enabled, QEMU exits IMMEDIATELY and the installer sees a QEMU error with
 * no line naming the real cause.
 *
 * THREE outcomes instead of two, the design decision that counts: "could not
 * ask" is NOT "not present". Only HYPERV_NO stops startup; if an unknown
 * Windows version or antivirus blocks the call, stopping would be worse than
 * trying. See hyperv_deve_fermare, split out specifically so it is testable. */
typedef enum {
    HYPERV_SI,
    HYPERV_NO,
    HYPERV_NON_SO
} HypervEsito;

HypervEsito hyperv_presente(void);
bool hyperv_deve_fermare(HypervEsito e);

#endif /* GUSCIO_H */
