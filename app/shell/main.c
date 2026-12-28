/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* main.c -- shell entry point: single instance, wiring, message loop.
 *
 * VM-LESS MODES, because every VM test costs two minutes of boot:
 *   --argomenti  assembles QEMU's command line, prints it, exits
 *   --config     prints resolved configuration and origin of each value */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shlobj.h>
#include "shell.h"
#include "download.h"
#include "image-state.h"
#include "profile-lock.h"
#include "settings.h"
#include "config-save.h"
#include "screenshot.h"
#include "app-library.h"
#include "file-export.h"
#include "orientation.h"

#define GUSCIO_MUTEX  "HabumiShell.instance"

static Config g_c;
static HANDLE g_profile_lock = INVALID_HANDLE_VALUE;

static void profilo_lock_chiudi(void)
{
    if (g_profile_lock != INVALID_HANDLE_VALUE) { CloseHandle(g_profile_lock); }
    g_profile_lock = INVALID_HANDLE_VALUE;
}

static int profilo_proteggi(void)
{
    g_profile_lock = profilo_lock_apri();
    if (g_profile_lock == INVALID_HANDLE_VALUE) { return 2; }
    if (profilo_recupero_pendente()) { profilo_lock_chiudi(); return 3; }
    return 0;
}

/* Outcome of guscio_radice_imposta (see top of main() for why), kept here
 * rather than local to main() because modo_argomenti and modo_config also open
 * the log on their own, and each must log the same line without recomputing --
 * computed once at the top of main() before branching on mode. */
static bool g_radice_ok;
static char g_radice[MAX_PATH];
static char g_radice_provato[MAX_PATH];

/* Named event winq signals when the user closes the Android window. See its
 * creation in main() for why. */
static HANDLE g_chiusura;
/* Set as soon as the user requests close (see WM_APP+1 in the message loop):
 * a variant switch arriving once close has begun (the download thread does not
 * know the user closed) must neither reopen the VM nor rewrite config.txt --
 * see variante_richiedi below. */
static bool g_chiudendo;
static bool g_gestione_dati;
static bool g_gestione_aggiornamento;

/* Offline manager launches after normal shutdown and thread cleanup. It
 * inherits no profile handle and bypasses the VM startup path. */
static void gestione_dati_avvia(void)
{
    char exe[MAX_PATH], command[MAX_PATH + 32];
    STARTUPINFOA startup = {0}; PROCESS_INFORMATION process = {0};
    int n = snprintf(exe, sizeof(exe), "%s\\Habumi.exe", g_radice);
    if (n < 0 || n >= (int)sizeof(exe)) return;
    n = snprintf(command, sizeof(command), "\"%s\" %s", exe,g_gestione_aggiornamento?"--update":"--data");
    if (n < 0 || n >= (int)sizeof(command)) return;
    startup.cb = sizeof(startup);
    if (CreateProcessA(exe, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                       NULL, g_radice, &startup, &process)) {
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
    } else {
        MessageBoxA(NULL,"Data management could not be opened. Start Habumi.exe --data from the installation folder.","Habumi",MB_OK|MB_ICONERROR);
    }
}

/* Keymap on/off state lives HERE and nowhere else.
 *
 * If the hotkey lived in winq and the button in the shell, they would desync
 * on first use: the button would say "off" while the map is on. One owner, one
 * path to change it -- which is why mappa_accendi/mappa_spegni (below) are the
 * ONLY code writing mappa_accesa: button, menu, and hotkey all go through
 * them.
 *
 * RegisterHotKey rather than a key caught in wndproc because the shell window
 * NEVER HAS FOCUS: focus stays on winq's window, a separate top-level window
 * (verified, no SetParent). A focus-bound shortcut would never fire.
 *
 * Declared cost: Ctrl+Alt+T is claimed system-wide on Windows, not just for the
 * guest. */
#define ID_HOTKEY_TASTI 1
static bool mappa_accesa;
static char mappa_profilo[MAX_PATH];

/* The profile menu lists .txt files inside runtime/keymaps. Learn commands
 * always act on the LAST profile selected from the menu, even if the map is
 * currently off: that is what "on the currently chosen profile" means. */
#define MAPPA_CARTELLA          "runtime/keymaps"
#define MAPPA_MENU_MAX          64
#define ID_MENU_SPEGNI          2001
#define ID_MENU_IMPARA_TOCCO    2002
#define ID_MENU_IMPARA_JOYSTICK 2003
#define ID_MENU_PROFILO_BASE    3000
/* Full paths listed in the last menu shown, indexed by
 * (id_scelto - ID_MENU_PROFILO_BASE): TrackPopupMenu blocks on the same
 * thread, so the table stays valid from menu build until selection closes it,
 * and is unneeded afterward. */
static char mappa_menu_percorsi[MAPPA_MENU_MAX][MAX_PATH];

/* Loads configuration and applies guest scaling in one place.
 *
 * THREE CALLERS: modo_argomenti, modo_config, and main. Previously each
 * repeated path building and config_carica, and with dpi_applica_scala_guest
 * that would become three copies of three lines. The twin duplication
 * (adb.exe's path) was already unified in guscio_percorso_accanto after two
 * copies diverged: do not create a third form.
 *
 * Scale comes from dpi_di_sistema rather than dpi_di_finestra because two of
 * the three callers open no window, so no HWND exists. It is also the right
 * value: guest resolution is decided once before the Android window exists, so
 * primary monitor density at launch is the only available info. On mixed-scale
 * multi-monitor setups this is a limitation, declared in app/SHELL.md. */
static void configurazione_risolta(Config *c)
{
    char percorso[MAX_PATH];

    /* Next to the EXECUTABLE, not cwd: final-review Blocker 3.
     * guscio_percorso_accanto does not depend on cwd at all (uses
     * GetModuleFileNameA), so it reads config.txt even if the product root was
     * not recognized at startup (see guscio_radice_imposta in adb.c, called at
     * the top of main()). Images under guest/images/..., by contrast, are
     * relative paths: they DO depend on cwd, which is why main() sets root as
     * cwd before getting here. */
    guscio_percorso_accanto("config.txt", percorso, sizeof(percorso));
    config_carica(c, percorso);
    dpi_applica_scala_guest(c, dpi_di_sistema());
}

/* Logs which root the product picked for itself -- or, if
 * guscio_radice_imposta (called at top of main(), BEFORE registro_apri) did
 * not verify it, which path it looked for without finding. Three callers,
 * like configurazione_risolta: modo_argomenti, modo_config, and main each open
 * the log on their own, and each logs this RIGHT AFTER registro_apri(), so the
 * root outcome is the first line written -- even before main()'s DPI line. */
static void radice_registra(void)
{
    if (g_radice_ok) {
        registro_riga(REG_GUSCIO, "product root: %s", g_radice);
    } else {
        registro_riga(REG_GUSCIO, "product root NOT VERIFIED: "
                      "looked for %s, not found", g_radice_provato);
    }
}

/* EnumWindows callback for istanza_unica: compares window class instead of
 * trusting a name lookup. Returns FALSE (stop) as soon as found, TRUE
 * (continue) otherwise, per Win32's EnumWindowsProc contract. */
static BOOL CALLBACK istanza_trova_finestra(HWND h, LPARAM lp)
{
    char classe[64];

    if (GetClassNameA(h, classe, sizeof(classe)) &&
        !strcmp(classe, "HabumiShell")) {
        *(HWND *)lp = h;
        return FALSE;
    }
    return TRUE;
}

/* SINGLE INSTANCE, and not for aesthetics: two QEMUs on the same data.img
 * CORRUPT it, which happens on a double-click. A named mutex is the Win32 way
 * to enforce it; the first instance's window is brought forward because the
 * user asked to see it, not be ignored. */
static bool istanza_unica(void)
{
    HANDLE m = CreateMutexA(NULL, TRUE, GUSCIO_MUTEX);

    if (!m) {
        MessageBoxA(NULL, "Habumi cannot acquire its runtime guard. Android was not started.",
                    "Habumi", MB_OK | MB_ICONERROR);
        return false;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND altra = NULL;

        /* NOT FindWindowA: Task 5's report documents that IN THIS SAME
         * ENVIRONMENT FindWindowA with this class returned handle 0 while
         * EnumWindows found it -- so shutdown verification had to rewrite its
         * script to use EnumWindows, leaving production code with FindWindowA.
         * "Bring first window forward" had never truly been verified. So we
         * enumerate actual top-level windows comparing class by hand instead
         * of trusting an API that proved unreliable here. */
        EnumWindows(istanza_trova_finestra, (LPARAM)&altra);
        if (altra) {
            if(apps_requested() && !apps_forward(altra)){
                MessageBoxA(NULL,"The app request was refused. Check that this profile is open and no launch is pending.","Habumi",MB_OK|MB_ICONINFORMATION);
            }
            ShowWindow(altra, SW_RESTORE);
            SetForegroundWindow(altra);
        } else {
            MessageBoxA(NULL,
                "Another Habumi instance is starting, closing or performing storage maintenance.\nWait for it to finish before starting Android.",
                "Habumi", MB_OK | MB_ICONINFORMATION);
        }
        CloseHandle(m);
        return false;
    }
    return true;
}

static int modo_argomenti(void)
{
    char buf[4096];

    registro_apri();
    radice_registra();
    config_default(&g_c);
    /* config.txt is read next to the EXECUTABLE, not cwd: see
     * guscio_percorso_accanto in adb.c for why (final-review Blocker 3:
     * before this fix the shipped file was never read). Root itself was
     * already chosen at the top of main() before reaching here. */
    configurazione_risolta(&g_c);
    if (!vm_argomenti(&g_c, buf, sizeof(buf))) {
        printf("QEMU arguments do not fit in the buffer\n");
        return 1;
    }
    printf("%s\n", buf);
    return 0;
}

/* Strips trailing \r and \n from s in place. Local helper instead of exporting
 * pota() from config.c: a single caller ("wm density" output logged in
 * VM_PRONTO) does not justify sharing it across files, and pota() also trims
 * leading spaces, unneeded here. */


/* Both hz and densita give 0 a special meaning (automatic for hz, unchanged
 * for densita), and printing a bare zero in --config would not say so: it
 * would look like any other value. buf must outlive the printf consuming it:
 * the caller declares and passes it. */
static const char *forma_o_zero(int v, char *buf, int max, const char *zero)
{
    if (v == 0) {
        return zero;
    }
    snprintf(buf, max, "%d", v);
    return buf;
}

static int modo_config(void)
{
    char buf[8192];
    char hz_buf[16], densita_buf[16];

    registro_apri();
    radice_registra();
    /* So Habumi.exe --config shows the DPI decision without booting the VM:
     * see the twin comment in main(). */
    registro_riga(REG_GUSCIO, "%s", dpi_esito());
    config_default(&g_c);
    /* variant=%s is here because without it you cannot tell at a glance what
     * will run: names are ASYMMETRIC (vanilla is system.img with no suffix,
     * see variants.c), so "vcpu=6 memory=6144 ..." alone does not tell whether
     * this config boots vanilla or gapps. STATIC twin of the log line
     * vm_argomenti writes at runtime (see vm.c): --config exists to inspect
     * resolved config without launching anything, and without this key it
     * would miss the one thing that says so. */
    printf("--- defaults\n  vcpu=%d memory=%d %dx%d retries=%d adb_port=%d "
           "clipboard_port=%d gl=%s gl_flush_wait=%s audio=%s guest_scale=%s "
           "hz=%s battery_hz=%d density=%s "
           "variant=%s\n",
           g_c.vcpu,
           g_c.memoria, g_c.larghezza, g_c.altezza, g_c.riprove,
           g_c.porta_adb, g_c.porta_appunti, g_c.gl,
           g_c.gl_attesa_flush ? "yes" : "no", g_c.audio ? "on" : "off",
           g_c.scala_guest ? "yes" : "no",
           forma_o_zero(g_c.hz, hz_buf, sizeof(hz_buf), "auto"),
           g_c.hz_batteria,
           forma_o_zero(g_c.densita, densita_buf, sizeof(densita_buf),
                        "unchanged"),
           var_testo(g_c.variante));
    /* Same path next to the executable as modo_argomenti and main(): see
     * guscio_percorso_accanto in adb.c for why. */
    configurazione_risolta(&g_c);
    printf("--- resolved\n  vcpu=%d memory=%d %dx%d retries=%d adb_port=%d "
           "clipboard_port=%d gl=%s gl_flush_wait=%s audio=%s guest_scale=%s "
           "hz=%s battery_hz=%d density=%s "
           "variant=%s\n",
           g_c.vcpu,
           g_c.memoria, g_c.larghezza, g_c.altezza, g_c.riprove,
           g_c.porta_adb, g_c.porta_appunti, g_c.gl,
           g_c.gl_attesa_flush ? "yes" : "no", g_c.audio ? "on" : "off",
           g_c.scala_guest ? "yes" : "no",
           forma_o_zero(g_c.hz, hz_buf, sizeof(hz_buf), "auto"),
           g_c.hz_batteria,
           forma_o_zero(g_c.densita, densita_buf, sizeof(densita_buf),
                        "unchanged"),
           var_testo(g_c.variante));
    printf("--- ignored settings\n");
    while (registro_nuove(buf, sizeof(buf))) {
        printf("%s", buf);
    }
    return 0;
}

/* --- keymap: state, pipe, menu ------------------------------------------ */

/* Turns on: sends the pipe command and, ONLY if delivered, updates state and
 * button. If the pipe fails, QEMU's map did not change: saying "on" here would
 * be the exact desync single-owner state avoids. tubo_mappa_carica already
 * logged the cause (missing pipe, busy pipe, other Windows error); this line
 * adds only the CONSEQUENCE seen here, like ID_RUOTA does for tubo_risoluzione
 * below. */
static void mappa_accendi(const char *percorso)
{
    if (!tubo_mappa_carica(percorso)) {
        registro_riga(REG_GUSCIO, "keys: the command pipe did not "
                      "deliver the load of %s", percorso);
        return;
    }
    snprintf(mappa_profilo, sizeof(mappa_profilo), "%s", percorso);
    mappa_accesa = true;
    finestra_bottone_tasti(true);
    registro_riga(REG_GUSCIO, "keys: map on, profile %s", percorso);
}

static void mappa_spegni(void)
{
    if (!tubo_mappa_spegni()) {
        registro_riga(REG_GUSCIO, "keys: the command pipe did not "
                      "deliver the switch-off");
        return;
    }
    mappa_accesa = false;
    finestra_bottone_tasti(false);
    registro_riga(REG_GUSCIO, "keys: map off");
}

/* Called by the system hotkey (Ctrl+Alt+T): toggles based on the single state.
 * If off and no profile was ever picked from the menu, there is nothing to
 * turn on: log it and send nothing instead of sending "mappa carica" with an
 * empty path. */
static void mappa_alterna(void)
{
    if (mappa_accesa) {
        mappa_spegni();
        return;
    }
    if (mappa_profilo[0] == '\0') {
        registro_riga(REG_GUSCIO, "keys: no profile chosen, open the "
                      "keys menu to pick a map");
        return;
    }
    mappa_accendi(mappa_profilo);
}

/* Sends "mappa impara <tipo> <percorso>" on the currently selected profile.
 *
 * On/off state is intentionally NOT touched here, and winq makes that right:
 * entering learn mode turns the map off and releases fingers on its own, yet
 * when learn mode exits -- success, failure, or cancel, all three -- it
 * RESTORES the prior state instead of picking a new one (winq-window.c,
 * winq_mappa_impara_azzera). Learning is therefore a bracket restoring the
 * same state: afterward the map is on iff it was on before, exactly what this
 * button already says.
 *
 * Setting mappa_accesa = false here would be wrong in the common case -- learn
 * a key while the map is on, and afterward it is still on: the button would
 * lie until clicked again. With no way to recover: the pipe is ONE-WAY (as for
 * rotation, see ID_RUOTA below), so winq's temporary off state is invisible
 * here and cannot be observed. State stays with its owner -- THE SHELL, spec
 * section 10 -- and neither changes it behind the other's back. */
static void mappa_impara(const char *tipo)
{
    if (mappa_profilo[0] == '\0') {
        registro_riga(REG_GUSCIO, "keys: no profile chosen, there is "
                      "nothing to learn into without a file");
        return;
    }
    if (!tubo_mappa_impara(tipo, mappa_profilo)) {
        registro_riga(REG_GUSCIO, "keys: the command pipe did not "
                      "deliver the learn command (%s)", tipo);
        return;
    }
    registro_riga(REG_GUSCIO, "keys: learn mode (%s) requested on %s", tipo,
                  mappa_profilo);
}

/* Menu label for a file: filename without ".txt". FindFirstFileA already
 * filtered by "*.txt", so every name here ends in that 4-char suffix. */
static void mappa_etichetta(const char *nomefile, char *dest, int max)
{
    size_t n = strlen(nomefile);

    if (n > 4) {
        n -= 4;
    }
    snprintf(dest, (size_t)max, "%.*s", (int)n, nomefile);
}

/* Builds the profile menu and runs the user's choice.
 *
 * SetForegroundWindow before and PostMessageA(WM_NULL) after are Microsoft's
 * documented fix for menus refusing to dismiss when the owning window is not
 * foreground -- and the shell window, never holding focus (see
 * ID_HOTKEY_TASTI), is the exact case at risk. */
static void mappa_menu_mostra(HWND bottone)
{
    HMENU menu;
    WIN32_FIND_DATAA dati;
    HANDLE trova;
    int n = 0;
    RECT r;
    UINT scelta;

    menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    trova = FindFirstFileA(MAPPA_CARTELLA "\\*.txt", &dati);
    if (trova != INVALID_HANDLE_VALUE) {
        do {
            char etichetta[MAX_PATH];

            if (dati.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                continue;
            }
            if (n >= MAPPA_MENU_MAX) {
                break;
            }
            snprintf(mappa_menu_percorsi[n], MAX_PATH, "%s\\%s",
                     MAPPA_CARTELLA, dati.cFileName);
            mappa_etichetta(dati.cFileName, etichetta, sizeof(etichetta));
            AppendMenuA(menu, MF_STRING, ID_MENU_PROFILO_BASE + n, etichetta);
            n++;
        } while (FindNextFileA(trova, &dati));
        FindClose(trova);
    }
    if (n == 0) {
        /* Missing or empty folder: one disabled entry saying where to put the
         * files. An empty menu explains nothing to first-time users. */
        AppendMenuA(menu, MF_STRING | MF_GRAYED, 0,
                    "put profiles in runtime\\keymaps\\*.txt");
    }
    AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(menu, MF_STRING, ID_MENU_SPEGNI, "disable key map");
    AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
    /* "learn" without a chosen profile would send an empty path: keep both
     * items disabled until the user picks one. */
    AppendMenuA(menu, MF_STRING | (mappa_profilo[0] ? MF_ENABLED : MF_GRAYED),
                ID_MENU_IMPARA_TOCCO, "learn a key");
    AppendMenuA(menu, MF_STRING | (mappa_profilo[0] ? MF_ENABLED : MF_GRAYED),
                ID_MENU_IMPARA_JOYSTICK, "learn the joystick");

    GetWindowRect(bottone, &r);
    SetForegroundWindow(finestra_handle());
    scelta = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN |
                                  TPM_TOPALIGN, r.left, r.bottom, 0,
                                  finestra_handle(), NULL);
    PostMessageA(finestra_handle(), WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (scelta) {
    case 0:
        break;
    case ID_MENU_SPEGNI:
        mappa_spegni();
        break;
    case ID_MENU_IMPARA_TOCCO:
        mappa_impara("touch");
        break;
    case ID_MENU_IMPARA_JOYSTICK:
        mappa_impara("joystick");
        break;
    default:
        if (scelta >= (UINT)ID_MENU_PROFILO_BASE &&
            scelta - (UINT)ID_MENU_PROFILO_BASE < (UINT)n) {
            mappa_accendi(mappa_menu_percorsi[scelta -
                                              (UINT)ID_MENU_PROFILO_BASE]);
        }
        break;
    }
}

/* --- variant: networking, space, menu -----------------------------------
 *
 * THIS SECTION IS THE UI of the selector (Task sv-6): button and menu decide;
 * var_cosa_manca/var_spazio_necessario/var_manifesto_piu_recente (variants.c,
 * pure) and scarica_testo/scarica_file/scarica_sha256_file/
 * scarica_spazio_libero (download.c) do the work. They are WIRED together
 * here, just as the keymap section above wires pipe.c and the profile menu.
 *
 * WHY ITS OWN THREAD, not the window thread: 1.17 GB on that thread stalls
 * the message loop and Windows marks the program "not responding". Progress
 * returns to the window via registro_riga, which already has its own lock
 * (log.c) and is already called by other threads of this same program
 * (drop.c, clipboard.c, QEMU stderr thread in vm.c): no new channel is needed
 * to show progress "in the window", the log panel already is one.
 *
 * The REAL switch -- stopping the VM, writing config.txt, restarting -- CANNOT
 * run there: vm.c has no lock on its state, so every call to it must ALWAYS
 * run on the window thread. The download thread does everything else (network,
 * tar.exe, variants.txt) and then POSTS a message, just like
 * ap_consegna_a_windows does for incoming guest clipboard text.
 *
 * WHO DOES WHAT, since the boundary is the heart of this section:
 *
 *   WINDOW THREAD -- menu, confirmation and free-space check
 *   (variante_conferma), decision to start, real switch
 *   (variante_richiedi/variante_applica), exit wait (variante_ferma).
 *   Everything opening a window lives here: a MessageBoxA claiming a window on
 *   ANOTHER thread as owner disables it from outside while that window keeps
 *   receiving its WM_TIMERs.
 *
 *   DOWNLOAD THREAD (variante_thread_scarica) -- network, tar.exe,
 *   variants.txt. Opens no windows and never touches vm.c: talks only via the
 *   log and PostMessageA.
 *
 *   CHECK THREAD (variante_thread_classifica) -- sha256 of both images, once
 *   at startup.
 *
 * BOTH THREADS ARE JOINED ON EXIT, see variante_ferma. Not caution: they write
 * to the log, which the window thread is about to close. */

/* GUSCIO_MSG_VARIANTE_PRONTA (WM_APP+5) -- from download thread to shell
 * message handler when the switch is ready to apply -- moved to shell.h next
 * to the two clipboard ones: window.c needs the number now too, as fin_wndproc
 * delivers shell messages (see finestra_messaggi_guscio). */

#define ID_MENU_VARIANTE_ALTRA   4001
#define ID_MENU_VARIANTE_ANNULLA 4002

/* Display names as shown in the menu: uppercase "GAPPS", matching the spec and
 * how everyone refers to it -- var_testo() is for config.txt and variants.txt,
 * not the user, and returns lowercase "gapps". */
static const char *VARIANTE_NOME_MENU[VAR_QUANTE] = { "vanilla", "GAPPS" };

/* Manifest at a fixed URL (sv-vincoli.md). The ARCHIVE URL is not, and since
 * this fix is no longer reconstructed here: var_manifesto_piu_recente already
 * extracts it from the chosen entry's "url" field (see VarVoce.url in
 * variants.h).
 *
 * Previously it was built by concatenating a fixed base to the filename --
 * worked, VERIFIED char-for-char against the real manifest on 08/08/2026 --
 * yet it was a trap waiting for the next image type added: SourceForge paths
 * differ across image types (system has the "lineage/" segment, vendor a few
 * hundred lines below does not). Reading the field the manifest already carries
 * closes that trap once and for all, for both. */
#define WAYDROID_OTA_REVISION "026205c747d314865fa18398375ff3b0e7bd7f70"
#define VARIANTE_URL_MANIFESTO_BASE \
    "https://raw.githubusercontent.com/waydroid/OTA/" WAYDROID_OTA_REVISION \
    "/system/lineage/" \
    "waydroid_arm64_only/"

/* Empty /data size, identical for both variants: a 4 GiB ext4 (data.c and
 * runtime/empty-data.zip). */
#define VARIANTE_DATI_BYTE ((uint64_t)4294967296ULL)

static const struct {
    const char *manifesto;     /* JSON filename under VARIANTE_URL_MANIFESTO_BASE */
    uint64_t archivio_byte;    /* ZIP size of the pinned 20260403 build, from
                                * the real manifest read 08/08/2026 (728517282
                                * and 1171824911 bytes -- "728 MB" and "1.17 GB"
                                * in the spec).
                                *
                                * Serves as a FALLBACK for users who have never
                                * downloaded: menu label and confirmation name
                                * the size, yet the REAL size lives in the
                                * manifest (network) or variants.txt (only if
                                * that variant was chosen once). On a fresh
                                * install neither exists, and without this
                                * constant the menu would only say "download
                                * required" -- silent to whoever still has to
                                * decide whether they have the bandwidth. The
                                * menu stays independent of Internet, the
                                * original design goal.
                                *
                                * A future build of a different size only makes
                                * this estimate slightly off, never unsafe: it
                                * shifts only the "not enough space" message
                                * and confirmation figure, never download
                                * safety, which scarica_file re-verifies using
                                * the manifest sha256. */
    uint64_t estratto_byte;    /* MEASURED on this machine 08/08/2026: size of
                                * system(-gapps).img AFTER extraction, for the
                                * pinned 20260403 build (system.img 1624354816
                                * bytes, system-gapps.img 2630660096 bytes --
                                * "1.62" and "2.63" GB in sv-vincoli.md and the
                                * spec). var_manifesto_piu_recente cannot give
                                * it: it is the size INSIDE the zip, not the
                                * download size, needed by var_spazio_necessario
                                * BEFORE downloading. If a future build has a
                                * different size, this number is only a
                                * slightly off estimate -- never unsafe: it
                                * shifts only "not enough space", never
                                * download safety, verified by sha256 inside
                                * scarica_file. */
} VARIANTE_RETE[VAR_QUANTE] = {
    { "VANILLA.json", 728517282ULL,  1624354816ULL },
    { "GAPPS.json",   1171824911ULL, 2630660096ULL },
};

/* How long exit waits for the download thread. The common case is immediate:
 * the progress callback sees cancellation every 64 KB block, and tar.exe is
 * killed within one poll step plus VARIANTE_TAR_MORTE_MS.
 *
 * THE LONG CASE IS AN IN-FLIGHT NETWORK CALL, now ARITHMETIC instead of hope.
 * download.c sets explicit WinHttpSetTimeouts (5 s resolve, 10 s connect,
 * 30 s send, 30 s per receive), so an in-flight request returns at worst after
 * 5+10+30 (WinHttpSendRequest) + 30 (WinHttpReceiveResponse) + 30 (in-flight
 * read) = 105 s. 120 s covers that cap with margin.
 *
 * The previous number was 60 s, justified by a timeout NOBODY enforced: the
 * comment claimed "WinHTTP's receive timeout, 30 s default", yet download.c
 * never called WinHttpSetTimeouts. All defaults applied, including UNLIMITED
 * name resolution -- if the network had just dropped the thread could hang
 * forever, the wait timed out, and the rest of main() destroyed the log under
 * a live thread. download.c's timeouts close the root cause; the bool this
 * function now returns (see variante_ferma) is the safety net if that math is
 * ever wrong. */
#define VARIANTE_FERMA_MS 120000
/* How long exit waits for the startup image-check thread, and what it is
 * sized on: two sha256s over 4.25 GB total (1.62 + 2.63), MEASURED in ~8 s on
 * this machine, ~530 MB/s on an idle NVMe. Checking stops only BETWEEN images
 * (scarica_sha256_file does not split mid-file), so worst case is one full
 * image started right before the stop request.
 *
 * The old 15 s was under 2x measured, and 2x is not margin on disk-bound I/O:
 * the same 4.25 GB on a spinning disk, or an NVMe contended with QEMU boot and
 * a running download, runs at 70-100 MB/s, i.e., 45-60 s. 60 s covers that.
 * Free in the normal case: this thread starts at launch and finishes long
 * before exit, because the VM takes two minutes to boot. */
#define VARIANTE_CLASSE_FERMA_MS 60000
/* How often cancellation is checked while tar.exe extracts. */
#define VARIANTE_TAR_PASSO_MS 200
/* How long to wait for tar.exe to die AFTER TerminateProcess. It was 200 ms,
 * reusing the poll step above, which is not enough: TerminateProcess REQUESTS
 * termination and returns immediately, yet the process truly dies only once
 * the kernel finishes its in-flight writes -- here a 2.63 GB image. Without
 * this longer wait the still-alive tar.exe holds open the file we are about
 * to delete, DeleteFileA and RemoveDirectoryA fail, and gigabytes stay on
 * disk. */
#define VARIANTE_TAR_MORTE_MS 10000

/* 0 = no switch in progress. Same principle as ril_in_corso in drop.c: check
 * and acquire must be ONE operation. */
static volatile LONG variante_in_corso;
/* >0 = STOP. Two different requests, one flag, because to the network thread
 * they are the same: the user picked "cancel" from the menu, or the shell is
 * closing (WM_APP+1 and variante_ferma). The progress callback (below) reads
 * it on every block and returns false: scarica_file itself, not this file,
 * stops while leaving ".parziale" for next time (see download.h). Also checked
 * between steps (after manifest, after download) and in the tar.exe wait loop. */
static volatile LONG variante_annulla;
/* Which variant is downloading, solely for the "downloading %s" menu label.
 *
 * TOUCHED ONLY BY THE WINDOW THREAD: variante_menu_mostra writes it after
 * taking variante_in_corso and before starting the thread, and the same menu
 * reads it back. The download thread does NOT read it -- it gets the variant
 * as its CreateThread argument. The previous comment claimed a cross-thread
 * write order ("BEFORE raising variante_in_corso") that the code did not
 * enforce and nobody uses: there is no cross-thread contract here, better to
 * say so than document a false one. */
static VarNome variante_v_in_corso;
/* Handles of the two threads in this section. KEPT instead of closed right
 * away: their owner joins them in variante_ferma, just like clipboard.c does
 * with ap_thread_h. See variante_ferma for what breaks without that wait. */
static HANDLE variante_thread_h;
static HANDLE variante_classe_thread_h;

/* CLASSIFICATION OF BOTH VARIANTS, computed once at startup on a background
 * thread (variante_classifica_avvia) and thereafter only READ by the menu.
 *
 * WHY NOT COMPUTE WHEN OPENING THE MENU, where it used to live: classifying
 * means sha256 over a 1.6-2.6 GB image, ~5 s for GAPPS on the WINDOW THREAD --
 * past the threshold where Windows marks it "not responding". And the real
 * cost is not frozen paint: main()'s message loop also drives vm_passo() and
 * polls the close event, so for the full hash the state machine froze and
 * closing the Android window was ignored.
 *
 * variante_classe_pronta is raised AFTER filling the other two (full barrier:
 * InterlockedExchange), and readers check it BEFORE touching them. */
static volatile LONG variante_classe_pronta;
static VarMancante variante_classe[VAR_QUANTE];
static VarStato variante_classe_stato;

/* Cancellation flag read properly: volatile stops the compiler from caching
 * it in a register, but is not a barrier, and another thread writes it. Same
 * form as ap_thread in clipboard.c. */
static bool variante_annullato(void)
{
    return InterlockedCompareExchange(&variante_annulla, 0, 0) != 0;
}

/* A variant switch is waiting for the VM to finish stopping: see VM_USCITO in
 * the message loop. Touched ONLY by the window thread. */
static bool variante_riavvio_pendente;
static VarNome variante_riavvio_a;

/* Folder containing percorso, with trailing slash. Same logic as
 * dati_cartella_temp (data.c) and sc_cartella_di (download.c): var_percorsi
 * writes '/', the rest of the shell '\', so both are recognized. NOT shared
 * with the other two copies for the same reason noted there: data.c and
 * download.c stay independent of main.c, and main.c does not become a third
 * thing they depend on. */
static void variante_cartella_di(const char *percorso, char *dest, size_t max)
{
    const char *sep_win = strrchr(percorso, '\\');
    const char *sep_unix = strrchr(percorso, '/');
    const char *sep = sep_win;
    size_t dir_len;

    if (sep_unix && (!sep || sep_unix > sep)) {
        sep = sep_unix;
    }
    dir_len = sep ? (size_t)(sep - percorso) + 1 : 0;
    if (dir_len == 0) {
        snprintf(dest, max, ".");
        return;
    }
    snprintf(dest, max, "%.*s", (int)dir_len, percorso);
}

/* Extracts "system.img" from archivio into a temp folder NEXT TO
 * immagine_finale (SAME VOLUME: dati_cartella_temp and dati_comando_estrai are
 * the same pure functions data.c uses for /data, reused as-is -- they neither
 * know nor care whether the target is /data or a system image) and moves it
 * onto immagine_finale with MoveFileExA: the same atomic rename as
 * dati_crea_se_manca, except REPLACING an existing file -- see the comment at
 * the call site, because that detail alone decides whether you can switch back
 * to the other variant.
 *
 * TWO DIFFERENCES from dati_crea_se_manca: no "already exists" check here (the
 * caller already decided via var_cosa_manca that this image needs rebuilding)
 * and the filename inside the zip is fixed to "system.img" -- what Waydroid's
 * official archives use for the system image regardless of the .zip filename
 * (verified 08/08/2026 by downloading the real manifest: filename changes with
 * date and romtype, "system.img" inside does not). */
static bool variante_estrai_immagine(const char *archivio,
                                     const char *immagine_finale,
                                     char *errore, size_t errore_n)
{
    char cartella_temp[MAX_PATH];
    char comando[2 * MAX_PATH + 32];
    char estratto[MAX_PATH];
    DWORD errore_dir;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD esito_processo;

    errore[0] = '\0';

    if (SearchPathA(NULL, "tar.exe", NULL, 0, NULL, NULL) == 0) {
        snprintf(errore, errore_n,
                "Cannot extract %s: tar.exe was not found. Windows 11 "
                "includes it in System32", archivio);
        return false;
    }
    if (!dati_cartella_temp(cartella_temp, sizeof(cartella_temp),
                            immagine_finale)) {
        snprintf(errore, errore_n,
                "The temporary folder path for %s is too "
                "long", immagine_finale);
        return false;
    }
    if (snprintf(estratto, sizeof(estratto), "%s\\system.img", cartella_temp)
        >= (int)sizeof(estratto)) {
        snprintf(errore, errore_n,
                "The extracted file path in %s is too long",
                cartella_temp);
        return false;
    }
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
                "The extraction command for %s does not fit in the buffer", archivio);
        DeleteFileA(estratto);
        RemoveDirectoryA(cartella_temp);
        return false;
    }

    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, comando, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        snprintf(errore, errore_n,
                "Cannot start tar.exe to extract %s (%lu)", archivio,
                GetLastError());
        DeleteFileA(estratto);
        RemoveDirectoryA(cartella_temp);
        return false;
    }
    /* NOT WaitForSingleObject(..., INFINITE), the difference between closing
     * the shell instantly and waiting minutes after the window is gone:
     * extracting 2.63 GB takes minutes, and closing during extraction would
     * leave the process alive with nothing left to show. Poll cancellation on
     * each step and KILL tar.exe: everything it was writing lives in the temp
     * folder, which we TRY to delete right below -- whether or not that
     * succeeds, no product file is left half-written, because the real image
     * appears only from the rename at the end of this function. */
    for (;;) {
        DWORD atteso = WaitForSingleObject(pi.hProcess, VARIANTE_TAR_PASSO_MS);

        if (atteso != WAIT_TIMEOUT) {
            break;   /* finished, or wait failed: exit code gives the result */
        }
        if (variante_annullato()) {
            /* CHECK BOTH OUTCOMES, and log what REALLY happened. Previously
             * neither was checked and the message still claimed "the temporary
             * folder was cleaned up": with a multi-GB write in flight child
             * death is not instant, the 200 ms wait expired, DeleteFileA and
             * RemoveDirectoryA failed on the still-open file, and up to
             * 2.63 GB stayed on disk while the log swore otherwise. A lie in
             * the log is a bug like any other: readers decide based on it. */
            BOOL ucciso = TerminateProcess(pi.hProcess, 1);
            DWORD morte = WaitForSingleObject(pi.hProcess,
                                              VARIANTE_TAR_MORTE_MS);
            bool pulita;
            DWORD errore_pulizia;

            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            /* Try cleaning up either way, even if the child looked alive: it
             * may have died between the timed-out wait and these two lines, in
             * which case cleanup really succeeds. RemoveDirectoryA's result --
             * not TerminateProcess's nor the wait's -- tells the truth about
             * what remains: a non-empty folder will not delete. */
            DeleteFileA(estratto);
            pulita = RemoveDirectoryA(cartella_temp) != 0;
            errore_pulizia = pulita ? 0 : GetLastError();
            if (!pulita) {
                registro_riga(REG_GUSCIO, "variant: %s is NOT deleted (%lu) "
                              "-- TerminateProcess %s, tar.exe %s: the folder "
                              "stays on disk and must be removed by hand",
                              cartella_temp, (unsigned long)errore_pulizia,
                              ucciso ? "succeeded" : "FAILED",
                              morte == WAIT_OBJECT_0 ? "exited"
                                                     : "still running");
            }
            /* Short on purpose: the caller embeds it in a log line that
             * already names the archive, and REG_LUNGHEZZA is 256. The line
             * above names the folder, appearing only when needed. */
            snprintf(errore, errore_n, "Cancelled; the temporary folder %s",
                    pulita ? "was removed"
                           : "could NOT be removed");
            return false;
        }
    }
    esito_processo = 0;
    GetExitCodeProcess(pi.hProcess, &esito_processo);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (esito_processo != 0) {
        snprintf(errore, errore_n,
                "tar.exe exited with code %lu while extracting %s",
                esito_processo, archivio);
        DeleteFileA(estratto);
        RemoveDirectoryA(cartella_temp);
        return false;
    }
    /* MoveFileExA with MOVEFILE_REPLACE_EXISTING, not MoveFileA -- a BLOCKER,
     * not polish: MoveFileA fails with 183 (ERROR_ALREADY_EXISTS) when the
     * target exists, and half the entries here already have the file on disk
     * BY DEFINITION -- this runs for VAR_MANCA_IMMAGINE or
     * VAR_IMPRONTA_SBAGLIATA, and the latter requires immagine_c_e == true.
     *
     * The scenario is the first thing anyone testing a selector does: download
     * GAPPS, switch to it, then switch back to vanilla. system.img is already
     * there -- shipped with the product -- yet variants.txt lacks its line,
     * so it classifies as IMPRONTA_SBAGLIATA and the menu says "download
     * required". With MoveFileA, 728 MB downloaded, verified, extracted, and
     * the move failed with 183, leaving the archive on disk. Retrying hit the
     * same error forever: switching back was always impossible.
     *
     * MOVEFILE_COPY_ALLOWED is NOT added: the temp folder sits next to the
     * target (dati_cartella_temp), so this is always an atomic rename on the
     * same volume -- as in dati_crea_se_manca. Allowing copy would hide the
     * day it stopped being same-volume behind a multi-minute operation that
     * can leave a truncated image at the final path.
     *
     * PASSED TO dati_sposta_con_riprova, not called bare: this is THE EXACT
     * spot of the live-product failure that motivated that function (see
     * dati_sposta_con_riprova in shell.h) -- after downloading and verifying
     * 1.17 GB of GAPPS, this exact call failed with ERROR_ACCESS_DENIED (5)
     * on a non-read-only destination, and succeeded retrying BY HAND minutes
     * later without re-downloading. Throwing that away on the first no instead
     * of retrying a transient sharing conflict was the real bug, not the lock. */
    {
        DWORD ultimo_errore = 0;
        int tentativi = 0;

        if (!dati_sposta_con_riprova(estratto, immagine_finale,
                                     MOVEFILE_REPLACE_EXISTING, "image",
                                     &ultimo_errore, &tentativi)) {
            /* If retries exhaust here, the reader must know what made the
             * manual retry succeed: this function never touched archivio (the
             * downloaded zip), so retrying resumes at extraction, not download
             * -- the most valuable thing the user holds right now, unknowable
             * unless we say it. */
            if (dati_sposta_errore_e_transitorio(ultimo_errore)) {
                snprintf(errore, errore_n,
                        "Extracted %s but cannot move it to %s after %d "
                        "attempts (%lu) -- the downloaded archive stays on "
                        "disk; retrying will reuse it",
                        estratto, immagine_finale, tentativi,
                        (unsigned long)ultimo_errore);
            } else {
                snprintf(errore, errore_n,
                        "Extracted %s but cannot move it to %s (%lu)",
                        estratto, immagine_finale,
                        (unsigned long)ultimo_errore);
            }
            DeleteFileA(estratto);
            RemoveDirectoryA(cartella_temp);
            return false;
        }
    }
    DeleteFileA(estratto);
    RemoveDirectoryA(cartella_temp);
    return true;
}

/* --- classification, computed once and thereafter only read ------------- */

/* Status name for the log. Not the menu label (variante_menu_mostra builds
 * that with sizes): makes the startup on-disk summary line readable. */
static const char *variante_manca_testo(VarMancante m)
{
    switch (m) {
    case VAR_PRONTA:         return "ready";
    case VAR_MANCA_DATI:     return "/data missing";
    case VAR_MANCA_IMMAGINE: return "image missing";
    default:                 return "wrong hash";
    }
}

/* Checks disk for one variant: image present, data present, and image hash.
 * THIS is where the seconds go -- scarica_sha256_file on 1.6-2.6 GB -- so this
 * function must never run on the window thread. */
static VarMancante variante_classifica_una(const VarStato *s, VarNome v)
{
    const char *immagine;
    const char *dati;
    bool immagine_c_e;
    bool dati_ci_sono;
    bool sha_ok;
    char sha_file[VAR_SHA256_CIFRE + 1];
    char errore[256];

    var_percorsi(v, &immagine, &dati);
    immagine_c_e = GetFileAttributesA(immagine) != INVALID_FILE_ATTRIBUTES;
    dati_ci_sono = GetFileAttributesA(dati) != INVALID_FILE_ATTRIBUTES;
    sha_ok = immagine_c_e &&
             scarica_sha256_file(immagine, sha_file, errore, sizeof(errore));
    return var_cosa_manca(s, v, immagine_c_e, dati_ci_sono,
                          sha_ok ? sha_file : NULL);
}

/* Classifies BOTH variants and publishes the result. Both, not just the
 * inactive one, because the active variant changes during the session: after a
 * switch, the previous one becomes "the other" and the menu wants its status
 * without recomputing. */
static void variante_classifica_tutte(void)
{
    VarStato stato;
    char errore[256];
    int riga_err = 0;
    int i;

    if (!var_stato_leggi(&stato, "runtime/variants.txt", errore,
                         sizeof(errore), &riga_err)) {
        registro_riga(REG_GUSCIO, "variant: runtime/variants.txt line %d "
                      "is malformed (%s), treating it as absent", riga_err,
                      errore);
        memset(&stato, 0, sizeof(stato));
    }
    for (i = 0; i < VAR_QUANTE; i++) {
        /* Between images, not inside one: scarica_sha256_file does not abort
         * mid-file. Closing in the first seconds waits for at most one hash,
         * not two. */
        if (variante_annullato()) {
            /* NOT "the shell is closing": variante_annulla is ONE flag for TWO
             * requests (see the comment on the variable), and from here we
             * cannot tell a close from a menu "cancel". Today only close can
             * reach here -- buttons stay disabled until VM_PRONTO and this
             * thread has already finished -- yet the line asserts only what
             * this site truly knows: the day the other path opens, it will not
             * lie untouched. */
            registro_riga(REG_GUSCIO, "variant: image check "
                          "interrupted, a stop request arrived");
            return;
        }
        variante_classe[i] = variante_classifica_una(&stato, (VarNome)i);
    }
    variante_classe_stato = stato;
    /* AFTER filling the two above: see the comment on the variables. */
    InterlockedExchange(&variante_classe_pronta, 1);
    registro_riga(REG_GUSCIO, "variant: on-disk check done -- %s: %s, "
                  "%s: %s", var_testo(VAR_VANILLA),
                  variante_manca_testo(variante_classe[VAR_VANILLA]),
                  var_testo(VAR_GAPPS),
                  variante_manca_testo(variante_classe[VAR_GAPPS]));
}

static DWORD WINAPI variante_thread_classifica(LPVOID arg)
{
    (void)arg;
    variante_classifica_tutte();
    return 0;
}

/* Call ONCE at startup on the window thread, after creating the active
 * variant's /data (that block changes what is about to be classified) and
 * before vm_apri.
 *
 * The ~8 s this thread spends are invisible: boot already spends ~100 s
 * waiting for the VM, and window buttons stay disabled until VM_PRONTO.
 *
 * If the thread fails to start, classify HERE synchronously: startup takes a
 * few extra seconds once, but the menu stays alive instead of saying "still
 * verifying" forever. */
static void variante_classifica_avvia(void)
{
    variante_classe_thread_h = CreateThread(NULL, 0, variante_thread_classifica,
                                            NULL, 0, NULL);
    if (!variante_classe_thread_h) {
        registro_riga(REG_GUSCIO, "variant: the check thread did not "
                      "start (%lu), checking right here instead", GetLastError());
        variante_classifica_tutte();
    }
}

/* Variant switching uses the same atomic replacement as settings. On error,
 * the previous file remains available and the error is logged. */
static void variante_scrivi_configurazione(VarNome v)
{
    char path[MAX_PATH],error[256];
    guscio_percorso_accanto("config.txt",path,sizeof(path));
    ConfigChange change={"variant",var_testo(v)};
    if(!config_save(path,&change,1,error,sizeof(error))){
        registro_riga(REG_GUSCIO,"variant: %s The change applies only to this session.",error);
        return;
    }
    registro_riga(REG_GUSCIO,"variant: config.txt saved atomically with variant=%s",var_testo(v));
}

/* The REAL switch, called ONLY on the window thread and ONLY with the VM
 * stopped: creates /data if missing (like main() on first run, same reason --
 * initramfs bare-mounts it and stops if missing), writes config.txt, and
 * restarts the state machine. vm_apri() resets state to VM_PREPARA: the next
 * timer tick boots it just like initial startup. */
static void variante_applica(VarNome v)
{
    const char *dati;
    char errore_dati[256];
    bool creato = false;

    g_c.variante = v;
    var_percorsi(v, NULL, &dati);
    if (!dati_crea_se_manca("runtime/empty-data.zip", dati, &creato,
                            errore_dati, sizeof(errore_dati))) {
        registro_riga(REG_GUSCIO, "%s", errore_dati);
    } else {
        if (creato) {
            registro_riga(REG_GUSCIO, "/data created from runtime/empty-data.zip: "
                          "%s", dati);
        }
        /* /data now definitely exists: in-memory classification would still
         * say VAR_MANCA_DATI and lie the next time the menu opens. One of the
         * only two moments WE change it -- the other is end of download -- so
         * one of the only two places to refresh it. We are on the window
         * thread, the same thread that reads it. */
        if (variante_classe[v] == VAR_MANCA_DATI) {
            variante_classe[v] = VAR_PRONTA;
        }
    }
    variante_scrivi_configurazione(v);
    registro_riga(REG_GUSCIO, "variant: restarting with %s", var_testo(v));
    vm_apri(&g_c);
}

/* Requests switching to v. ALWAYS on the window thread: touches vm.c state,
 * which has no lock. Two callers: clicking a "ready" menu item (immediate) and
 * GUSCIO_MSG_VARIANTE_PRONTA after the download thread finishes.
 *
 * The real switch (variante_applica) happens ONLY once the VM has finished
 * stopping: writing over system.img/data.img under a running VM is the exact
 * bug MEASURED on 06/08/2026 that shaped this whole design (spec section 2) --
 * there it was a manual cp while QEMU held the image open; here the same race
 * would be avoided by luck instead of construction. */
static void variante_richiedi(VarNome v)
{
    if (g_chiudendo) {
        registro_riga(REG_GUSCIO, "variant: the shell is closing, switch "
                      "to %s ignored", var_testo(v));
        return;
    }
    if (v == g_c.variante) {
        return;   /* already active: nothing to do */
    }
    variante_riavvio_pendente = true;
    variante_riavvio_a = v;
    switch (vm_azione_chiusura(vm_stato())) {
    case CHIUSURA_SPEGNI:
        registro_riga(REG_GUSCIO, "variant: stopping the VM to switch to %s",
                      var_testo(v));
        finestra_fase("variant", "stopping");
        finestra_bottoni(false);
        vm_avvia_spegnimento();
        break;
    case CHIUSURA_ATTENDI:
        registro_riga(REG_GUSCIO, "variant: a shutdown is already running, the "
                      "switch to %s continues by itself when it ends",
                      var_testo(v));
        /* Disable buttons here too, like CHIUSURA_SPEGNI: the switch is now
         * committed (variante_riavvio_pendente is already set above) and
         * leaving them active during shutdown invites a second click that can
         * do no good -- the twin branch disabled them, this one did not, with
         * no reason for the difference. */
        finestra_bottoni(false);
        break;
    case CHIUSURA_DURA:
        vm_chiudi();
        variante_riavvio_pendente = false;
        variante_applica(v);
        break;
    }
}

/* Progress callback for scarica_file, on the download thread (NEVER the
 * window thread: see section header comment). Logs every 5 percentage points,
 * not every block: at 64 KB blocks (download.c) a 1.17 GB download calls this
 * ~18000 times, and 18000 log lines for one download would drown everything
 * else. variante_percento_ultimo resets in variante_thread_scarica before each
 * download. */
static int variante_percento_ultimo = -5;

static bool variante_avanzamento(uint64_t fatti, uint64_t totali, void *dato)
{
    VarNome v = *(VarNome *)dato;
    int percento = totali ? (int)((fatti * 100) / totali) : 0;

    if (percento >= variante_percento_ultimo + 5) {
        char taglia_fatti[32];
        char taglia_totali[32];

        rilascio_taglia(taglia_fatti, sizeof(taglia_fatti), (long long)fatti);
        rilascio_taglia(taglia_totali, sizeof(taglia_totali),
                        (long long)totali);
        registro_riga(REG_GUSCIO, "variant: downloading %s -- %s of %s (%d%%)",
                      var_testo(v), taglia_fatti, taglia_totali, percento);
        variante_percento_ultimo = percento;
    }
    return !variante_annullato();
}

/* Outcome of variante_thread_scarica for network failure and success, written
 * UNCONDITIONALLY on every call (not only when needed) and read ONLY after
 * joining the thread to completion -- same barrier as
 * vendor_esito_ok/vendor_esito_serve_rete (see their comment in the vendor
 * section below): the join is already synchronization, no volatile or
 * Interlocked needed.
 *
 * variante_menu_mostra -- this thread's original caller -- never reads them:
 * the log written by this thread suffices. They serve the newer caller,
 * variante_prepara_attiva (vendor section, called by main() when the active
 * variant is missing on first launch): it has no menu to return to and must
 * decide on its own whether to open a message box ("network needed") or just
 * rely on the log (every other reason, already logged by this thread). */
static bool variante_esito_ok;
static bool variante_esito_serve_rete;

/* Actual download: manifest, archive, extraction, archive deletion, writing
 * variants.txt. Runs on its own thread (see section header comment) and posts
 * GUSCIO_MSG_VARIANTE_PRONTA only if EVERY step succeeded -- on any mid-way
 * failure, logs why and exits without switching variant or touching
 * variants.txt: the active variant stays what it was.
 *
 * WHAT IT NO LONGER DOES, three things moved up to the window thread
 * (variante_menu_mostra):
 *
 *  - CONFIRMATION AND FREE-SPACE DIALOG. Two MessageBoxA calls used to run
 *    HERE owning a window on ANOTHER thread: such a modal disables its owner
 *    from outside while that window keeps getting WM_TIMERs watching for close
 *    -- DestroyWindow could run on the owner of a live modal on another
 *    thread. Plus confirmation popped up SECONDS after the click, after the
 *    network round-trip, when the user had stopped looking. Now both run
 *    before starting this thread. (This also makes variante_ferma safe:
 *    joining a thread stuck in a MessageBox would deadlock.)
 *
 *  - CLASSIFICATION. Used to compute a second sha256 of the same file the menu
 *    just verified. Now reads the one published by variante_classifica_tutte,
 *    which the caller already inspected before reaching here: this thread
 *    starts ONLY when a download is needed.
 *
 *  - CLEARING variante_annulla, which used to sit right before scarica_file
 *    and wiped out a cancel requested while fetching the manifest -- when the
 *    window is responsive and the menu already offers "cancel": the user saw
 *    "cancellation requested" in the log and 1.17 GB started anyway. Now
 *    cleared when the download is ACCEPTED, on the window thread; here the
 *    flag is only READ. */
static DWORD WINAPI variante_thread_scarica(LPVOID arg)
{
    VarNome v = (VarNome)(INT_PTR)arg;
    bool pronto = false;
    static char manifesto[65536];   /* today ~8 KB: network text, wide margin */
    char errore[512];
    char url_manifesto[256];
    char archivio_percorso[MAX_PATH];
    char cartella[MAX_PATH];
    char taglia[32];
    VarVoce voce;
    VarVoce voce_immagine;
    const char *immagine;
    const char *dati;
    /* Copy of the state published by the startup check: base we write the new
     * line onto, already holding the OTHER variant's line, which must not be
     * lost. */
    VarStato stato = variante_classe_stato;

    variante_esito_ok = false;
    variante_esito_serve_rete = false;
    var_percorsi(v, &immagine, &dati);
    snprintf(url_manifesto, sizeof(url_manifesto), "%s%s",
             VARIANTE_URL_MANIFESTO_BASE, VARIANTE_RETE[v].manifesto);

    registro_riga(REG_GUSCIO, "variant: checking the latest %s build on the "
                  "manifest", var_testo(v));
    if (!scarica_testo(url_manifesto, manifesto, sizeof(manifesto), errore,
                       sizeof(errore))) {
        registro_riga(REG_GUSCIO, "variant: manifest unreachable, "
                      "switch to %s cancelled: %s", var_testo(v), errore);
        variante_esito_serve_rete = true;
        goto fine;
    }
    /* FIRST OF TWO CANCELLATION GATES. Fetching the manifest takes seconds
     * while the window is alive and the menu already offers "cancel": without
     * this check, cancellation was only seen by the progress callback once
     * downloading had already started. */
    if (variante_annullato()) {
        registro_riga(REG_GUSCIO, "variant: download of %s cancelled "
                      "before it started", var_testo(v));
        goto fine;
    }
    if (!var_manifesto_piu_recente(manifesto, strlen(manifesto), &voce,
                                   errore, sizeof(errore))) {
        registro_riga(REG_GUSCIO, "variant: %s manifest unreadable, "
                      "switch cancelled: %s", var_testo(v), errore);
        goto fine;
    }

    variante_cartella_di(immagine, cartella, sizeof(cartella));
    snprintf(archivio_percorso, sizeof(archivio_percorso), "%s%s", cartella,
             voce.file);
    /* voce.url is the REAL address read from the manifest, no longer built
     * from a fixed base: see VARIANTE_URL_MANIFESTO_BASE above and VarVoce.url
     * in variants.h for why. */
    rilascio_taglia(taglia, sizeof(taglia), (long long)voce.byte);

    registro_riga(REG_GUSCIO, "variant: downloading %s (%s)", voce.file, taglia);
    variante_percento_ultimo = -5;
    if (!scarica_file(voce.url, archivio_percorso, voce.sha256, voce.byte,
                      variante_avanzamento, &v, errore, sizeof(errore))) {
        registro_riga(REG_GUSCIO, "variant: download of %s failed: %s",
                      voce.file, errore);
        variante_esito_serve_rete = true;
        goto fine;
    }
    /* SECOND GATE: scarica_file returns false when the callback cancels, so we
     * reach here only with the full archive. Still, cancellation can arrive at
     * the very last instant, and the 2.63 GB extraction below takes minutes. */
    if (variante_annullato()) {
        registro_riga(REG_GUSCIO, "variant: %s downloaded, but the cancellation "
                      "arrived: not extracting. The archive stays on disk and "
                      "will not be downloaded again next time", voce.file);
        goto fine;
    }
    registro_riga(REG_GUSCIO, "variant: %s downloaded and verified, extracting",
                  voce.file);

    if (!variante_estrai_immagine(archivio_percorso, immagine, errore,
                                  sizeof(errore))) {
        registro_riga(REG_GUSCIO, "variant: extraction of %s failed: %s",
                      voce.file, errore);
        goto fine;
    }
    /* The manifest authenticates the ZIP archive, while variants.txt classifies
     * the extracted image: two different payloads and two different hashes.
     * Keep archive filename and size on the entry, replacing only the stored
     * hash with the extracted image's hash. */
    if (!immagine_stato_voce(&voce, immagine, &voce_immagine, errore,
                             sizeof(errore))) {
        registro_riga(REG_GUSCIO, "variant: could not hash extracted %s: %s; "
                      "the archive stays on disk", var_testo(v), errore);
        goto fine;
    }
    if (!DeleteFileA(archivio_percorso)) {
        registro_riga(REG_GUSCIO, "variant: %s extracted, but I could not "
                      "delete the archive (%lu): it stays on disk",
                      voce.file, GetLastError());
    }

    stato.voci[v] = voce_immagine;
    if (!var_stato_scrivi(&stato, "runtime/variants.txt", errore,
                          sizeof(errore))) {
        /* THE ADVICE MUST BE TRUE. Previously it just said "retry", even
         * though the image was ALREADY moved into place: the next attempt
         * found a file without a variants.txt line, still IMPRONTA_SBAGLIATA,
         * and with MoveFileA it could never succeed. Now it succeeds (see
         * MOVEFILE_REPLACE_EXISTING in variante_estrai_immagine), yet costs a
         * full re-download: say so instead of leaving it to discovery. */
        registro_riga(REG_GUSCIO, "variant: %s is extracted and already in "
                      "place, but runtime/variants.txt cannot be written (%s): the "
                      "switch does NOT proceed", var_testo(v), errore);
        registro_riga(REG_GUSCIO, "variant: without that line the image stays "
                      "classified as a wrong hash, so another "
                      "attempt will DOWNLOAD IT AGAIN: free space or clear the "
                      "read-only flag on runtime/ before retrying");
        goto fine;
    }
    registro_riga(REG_GUSCIO, "variant: %s ready", var_testo(v));

    /* CLASSIFICATION REFRESHES HERE, the only moment a download can change it.
     * The extracted image's hash was computed above and written to state. Only
     * /data remains to check, costing one GetFileAttributesA.
     *
     * Write BEFORE clearing variante_in_corso below: the menu reads these two
     * variables only after seeing variante_in_corso == 0, and
     * InterlockedExchange is a full barrier. */
    variante_classe_stato = stato;
    variante_classe[v] = (GetFileAttributesA(dati) != INVALID_FILE_ATTRIBUTES)
                             ? VAR_PRONTA : VAR_MANCA_DATI;
    pronto = true;

fine:
    variante_esito_ok = pronto;
    if (pronto) {
        PostMessageA(finestra_handle(), GUSCIO_MSG_VARIANTE_PRONTA,
                    (WPARAM)v, 0);
    }
    InterlockedExchange(&variante_in_corso, 0);
    return 0;
}

/* Asks the user whether to proceed, and checks free space. ALL ON THE WINDOW
 * THREAD and BEFORE the network thread exists, because it alone owns this
 * window: a MessageBoxA owning another thread's window disables it from outside
 * while that window keeps getting WM_TIMERs watching for close.
 *
 * SIZE IS AN ESTIMATE -- cannot be otherwise without hitting the network
 * before asking permission: uses last time's real size if already downloaded
 * (variants.txt), otherwise the pinned build size (VARIANTE_RETE). The exact
 * manifest size still goes into the log once the thread reads it.
 *
 * Returns false if we should not proceed: user declined, or not enough space
 * (already reported in a dialog and in the log). */
static bool variante_conferma(VarNome altra, VarMancante m_altra,
                              uint64_t archivio_byte)
{
    const char *immagine;
    char cartella[MAX_PATH];
    char t_serve[32], t_liberi[32], t_manca[32], taglia[32];
    char msg[320];
    uint64_t serve;
    uint64_t liberi = 0;

    rilascio_taglia(taglia, sizeof(taglia), (long long)archivio_byte);
    snprintf(msg, sizeof(msg),
            "Using %s requires a download of about %s.\n\nContinue?",
            VARIANTE_NOME_MENU[altra], taglia);
    if (MessageBoxA(finestra_handle(), msg, "Habumi",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
        registro_riga(REG_GUSCIO, "variant: download of %s cancelled "
                      "by the user before it started", var_testo(altra));
        return false;
    }

    /* AT PEAK: the archive coexists with the extracted image until deleted,
     * and /data must be counted. A calculation scarica_file CANNOT do on its
     * own: it knows only the archive's byte count. */
    var_percorsi(altra, &immagine, NULL);
    variante_cartella_di(immagine, cartella, sizeof(cartella));
    serve = var_spazio_necessario(m_altra, archivio_byte,
                                  VARIANTE_RETE[altra].estratto_byte,
                                  VARIANTE_DATI_BYTE);
    if (scarica_spazio_libero(cartella, &liberi) && liberi >= serve) {
        return true;
    }
    rilascio_taglia(t_serve, sizeof(t_serve), (long long)serve);
    rilascio_taglia(t_liberi, sizeof(t_liberi), (long long)liberi);
    rilascio_taglia(t_manca, sizeof(t_manca),
                    (long long)(serve > liberi ? serve - liberi : 0));
    registro_riga(REG_GUSCIO, "variant: not enough space for %s: %s needed, "
                  "%s free on %s, %s short", var_testo(altra), t_serve,
                  t_liberi, cartella, t_manca);
    snprintf(msg, sizeof(msg),
            "Not enough space for %s.\n\nRequired: %s. Available: %s.\n"
            "An additional %s is needed.", VARIANTE_NOME_MENU[altra], t_serve, t_liberi,
            t_manca);
    MessageBoxA(finestra_handle(), msg, "Habumi",
                MB_OK | MB_ICONERROR);
    return false;
}

/* Builds the menu and acts on the choice.
 *
 * THE MENU IS A PURE READ: no hash, no disk access, no network. Classification
 * comes from variante_classifica_tutte, computed once at startup on a
 * background thread -- see variante_classe_pronta for what computing it here
 * used to cost. */
static void variante_menu_mostra(HWND bottone)
{
    HMENU menu;
    RECT r;
    UINT scelta;
    char etichetta[160];
    VarNome attiva = g_c.variante;
    VarNome altra = (attiva == VAR_GAPPS) ? VAR_VANILLA : VAR_GAPPS;
    /* Both initial values are never observed -- read only behind the menu item
     * the branch below adds, which exists only once the read occurred -- yet
     * they are the safe ones if someone later adds a path: "missing image" at
     * worst asks confirmation with size zero, whereas a convenient VAR_PRONTA
     * would switch to an image that might not exist. */
    VarMancante m_altra = VAR_MANCA_IMMAGINE;
    uint64_t archivio_byte = 0;
    bool classe_pronta =
        InterlockedCompareExchange(&variante_classe_pronta, 0, 0) != 0;
    bool scaricamento_in_corso =
        InterlockedCompareExchange(&variante_in_corso, 0, 0) != 0;

    /* BOTH READS SIT INSIDE THE BRANCH USING THEM, not above where they used to
     * live: comments already promised "after seeing the flag, never before" --
     * the other half of the barrier the other two threads raise when writing
     * -- yet the code read them UNCONDITIONALLY. Nothing showed, since the
     * early read fell into branches ignoring it, the exact way a true comment
     * turns false unnoticed. Now code enforces the promise: variante_classe
     * and variante_classe_stato are read only after seeing variante_in_corso
     * == 0 AND variante_classe_pronta == 1.
     *
     * SIZE IS PRESENT EVEN ON A FRESH INSTALL. Previously the label pulled it
     * only from variants.txt, which has a line for a variant ONLY once
     * downloaded: so "download required, 1.17 GB" was missing for anyone who
     * had downloaded nothing yet, the one person needing it. Fallback is the
     * pinned build size. */
    if (!scaricamento_in_corso && classe_pronta) {
        m_altra = variante_classe[altra];
        archivio_byte = variante_classe_stato.voci[altra].byte
                            ? variante_classe_stato.voci[altra].byte
                            : VARIANTE_RETE[altra].archivio_byte;
    }

    menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    if (scaricamento_in_corso) {
        snprintf(etichetta, sizeof(etichetta), "downloading %s",
                 var_testo(variante_v_in_corso));
        AppendMenuA(menu, MF_STRING | MF_GRAYED, 0, etichetta);
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING, ID_MENU_VARIANTE_ANNULLA,
                    "cancel download");
    } else {
        snprintf(etichetta, sizeof(etichetta), "%s (active)",
                VARIANTE_NOME_MENU[attiva]);
        AppendMenuA(menu, MF_STRING | MF_GRAYED | MF_CHECKED, 0, etichetta);

        if (!classe_pronta) {
            /* During the very first seconds of startup. Nearly unreachable --
             * buttons stay disabled until VM_PRONTO (~two minutes in) -- yet
             * saying so costs one line and beats a lying entry. */
            AppendMenuA(menu, MF_STRING | MF_GRAYED, 0,
                        "still verifying the images");
        } else {
            if (m_altra == VAR_PRONTA || m_altra == VAR_MANCA_DATI) {
                snprintf(etichetta, sizeof(etichetta), "%s -- ready",
                        VARIANTE_NOME_MENU[altra]);
            } else {
                char taglia[32];

                rilascio_taglia(taglia, sizeof(taglia),
                                (long long)archivio_byte);
                snprintf(etichetta, sizeof(etichetta),
                        "%s -- download required, %s", VARIANTE_NOME_MENU[altra],
                        taglia);
            }
            AppendMenuA(menu, MF_STRING, ID_MENU_VARIANTE_ALTRA, etichetta);
        }
    }

    GetWindowRect(bottone, &r);
    SetForegroundWindow(finestra_handle());
    scelta = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN |
                                  TPM_TOPALIGN, r.left, r.bottom, 0,
                                  finestra_handle(), NULL);
    PostMessageA(finestra_handle(), WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (scaricamento_in_corso) {
        if (scelta == ID_MENU_VARIANTE_ANNULLA) {
            registro_riga(REG_GUSCIO, "variant: cancellation requested "
                          "by the user");
            InterlockedExchange(&variante_annulla, 1);
        }
        return;
    }
    if (scelta != ID_MENU_VARIANTE_ALTRA) {
        return;   /* menu dismissed without selecting, or greyed item */
    }

    if (m_altra == VAR_PRONTA || m_altra == VAR_MANCA_DATI) {
        variante_richiedi(altra);
        return;
    }
    if (g_chiudendo) {
        registro_riga(REG_GUSCIO, "variant: the shell is closing, "
                      "download not started");
        return;
    }
    if (!variante_conferma(altra, m_altra, archivio_byte)) {
        return;
    }
    /* RE-CHECK g_chiudendo, not the same question as before: confirmation
     * above is a MessageBoxA, a nested message loop that can stay open as long
     * as the user wants, and since WM_APP+1 now runs inside modals too (see
     * guscio_messaggio), close may have STARTED while that box was open.
     * Without this second look, clicking "Yes" after WM_QUERYENDSESSION would
     * kick off a 1.17 GB download while Windows shuts down. */
    if (g_chiudendo) {
        registro_riga(REG_GUSCIO, "variant: the shell started "
                      "closing while I was asking for confirmation, download of %s "
                      "not started", var_testo(altra));
        return;
    }
    if (InterlockedCompareExchange(&variante_in_corso, 1, 0) != 0) {
        registro_riga(REG_GUSCIO, "variant: a switch is already running");
        return;
    }
    {
        /* CLEARING CANCELLATION LIVES HERE, where the download is ACCEPTED and
         * on the thread that will later cancel it: so it cannot wipe out a
         * cancel request arriving afterward. It used to live inside the thread
         * right before scarica_file, wiping out cancellations requested while
         * fetching the manifest. */
        InterlockedExchange(&variante_annulla, 0);
        variante_v_in_corso = altra;
        /* Handle from the previous run: close ONLY here, because the thread
         * it represents finished long ago (variante_in_corso was zero) and
         * variante_ferma must be able to rely on a valid handle until a new
         * one is created. */
        if (variante_thread_h) {
            CloseHandle(variante_thread_h);
            variante_thread_h = NULL;
        }
        variante_thread_h = CreateThread(NULL, 0, variante_thread_scarica,
                                         (LPVOID)(INT_PTR)altra, 0, NULL);
        if (!variante_thread_h) {
            registro_riga(REG_GUSCIO, "variant: I could not "
                          "start the download thread");
            InterlockedExchange(&variante_in_corso, 0);
        }
    }
}

/* Asks both threads in this section to stop and WAITS for them. Call on the
 * window thread before registro_chiudi.
 *
 * WHY WAIT, the exact same reason appunti_ferma waits for its thread: these
 * threads write to the log. The "if (!reg_aperto) return;" check at the top of
 * registro_riga sits OUTSIDE the lock, so a thread that just passed it calls
 * EnterCriticalSection on a section registro_chiudi meanwhile destroyed --
 * undefined behavior. Previously nobody waited: the handle closed right after
 * CreateThread, and closing the window at 40% download exited the process
 * KILLING the thread wherever it was:
 *   - inside var_stato_scrivi, where fopen("wb") had already truncated
 *     variants.txt before rewriting: the WORKING variant's line was lost,
 *     forcing it to re-download on next launch;
 *   - inside tar.exe, leaving the child alive and up to 2.63 GB in the temp
 *     folder nobody would ever clean up.
 * g_chiudendo was not and could not be enough: only the window thread checks
 * it, covering the last two seconds while leaving the prior ten minutes open.
 *
 * ON TIMEOUTS: if a wait times out, destroy and close NOTHING, just like
 * appunti_ferma -- the thread is still alive owning what it owns, and the
 * process is exiting anyway so the OS reclaims everything.
 *
 * THE RETURN VALUE IS THE SAFETY NET, why this function is no longer void.
 * false = at least one wait TIMED OUT, so a thread may still be inside
 * registro_riga. Caller must skip registro_chiudi: destroying that critical
 * section underneath is the same UB this wait exists to avoid, reduced from
 * "always" to "rare" rather than closed. Skipping loses nothing -- the log
 * flushes every line (see log.c) -- and process exit closes the FILE.
 *
 * BOTH WAITS ARE INDEPENDENT, not chained: previously we returned on the FIRST
 * timeout, leaving the check thread unwaited EVEN ONCE. They are two different
 * threads with two different budgets; one timing out says nothing about the
 * other. */
static bool variante_ferma(void)
{
    bool tutti_fermi = true;

    /* Same flag as menu "cancel": to the downloader, "user cancelled" and
     * "shell is closing" are the same request. */
    InterlockedExchange(&variante_annulla, 1);

    if (variante_thread_h) {
        if (WaitForSingleObject(variante_thread_h, VARIANTE_FERMA_MS) !=
            WAIT_OBJECT_0) {
            registro_riga(REG_GUSCIO, "variant: the download thread "
                          "did not stop in time, exiting without "
                          "waiting for it and without closing the log");
            tutti_fermi = false;
        } else {
            CloseHandle(variante_thread_h);
            variante_thread_h = NULL;
        }
    }
    if (variante_classe_thread_h) {
        if (WaitForSingleObject(variante_classe_thread_h,
                                VARIANTE_CLASSE_FERMA_MS) != WAIT_OBJECT_0) {
            registro_riga(REG_GUSCIO, "variant: the check thread did not "
                          "stop in time, exiting without waiting for it and "
                          "without closing the log");
            tutti_fermi = false;
        } else {
            CloseHandle(variante_classe_thread_h);
            variante_classe_thread_h = NULL;
        }
    }
    return tutti_fermi;
}

/* Stops the system hotkey and closes the window in one place: both paths
 * destroying the window (clean shutdown done, hard exit) would otherwise have
 * to remember this line. BEFORE DestroyWindow, not after: the handle must
 * still be valid when unregistering. */
static void guscio_chiudi_finestra(void)
{
    UnregisterHotKey(finestra_handle(), ID_HOTKEY_TASTI);
    DestroyWindow(finestra_handle());
}

/* ALL SHELL MESSAGES, IN ONE PLACE, delivered by fin_wndproc
 * (finestra_messaggi_guscio) instead of main()'s message loop.
 *
 * WHY NO LONGER IN THE LOOP, where they used to live. They were an
 * "if (msg.message == ...)" chain before DispatchMessage, which worked only
 * while that loop was the sole pump. It is not: every MessageBoxA and
 * TrackPopupMenu runs its OWN loop inside USER32, ignorant of that chain,
 * delivering messages straight to wndproc -- where they fell into
 * DefWindowProcA and VANISHED.
 *
 * THE CASE THAT MATTERS is Windows shutdown. WM_QUERYENDSESSION arrives even
 * at a window disabled by a modal, fin_wndproc posts WM_APP+1, and that
 * WM_APP+1 went nowhere: clean VM shutdown NEVER started, and Android took a
 * hard power cut with cache=writeback data.img mounted -- the exact Critical
 * Blocker vm_azione_chiusura exists to avoid. Same fate for WM_CLOSE from Task
 * Manager and GUSCIO_MSG_VARIANTE_PRONTA arriving while the user viewed a
 * confirmation. Moving the variant confirmation onto the window thread opened
 * this loss window: previously that modal ran on ANOTHER thread and main()'s
 * loop kept pumping.
 *
 * From here nothing is lost: ALL loops call wndproc, nested ones included.
 * Functions called below stay the same and run on the same window thread --
 * only WHO reaches them changed. */
#define UI_CONTROLLI_TIMER 2
static bool g_screenshot;
static wchar_t g_screenshot_folder[MAX_PATH];
static void CALLBACK ui_controlli_timer(HWND h, UINT messaggio, UINT_PTR id, DWORD ora)
{
    (void)messaggio; (void)ora;
    comandi_passo();
    apps_tick(&g_c,vm_stato()==VM_PRONTO,g_chiudendo);
    if(g_screenshot){
        wchar_t message[256];int result=screenshot_poll(message,256);
        if(result){
            g_screenshot=false;char text[256]={0};
            WideCharToMultiByte(CP_UTF8,0,message,-1,text,sizeof(text),NULL,NULL);
            registro_riga(REG_GUSCIO,"screenshot: %s",text);
            finestra_avviso(result>0?"Screenshot saved to Pictures\\Habumi.":text,false);
        }
    }
    if (!comandi_in_corso() && !g_screenshot) { KillTimer(h, id); }
}

static bool screenshot_folder(void)
{
    wchar_t pictures[MAX_PATH];
    if(FAILED(SHGetFolderPathW(NULL,CSIDL_MYPICTURES,NULL,SHGFP_TYPE_CURRENT,pictures)))return false;
    if(swprintf(g_screenshot_folder,MAX_PATH,L"%ls\\Habumi",pictures)<0)return false;
    return CreateDirectoryW(g_screenshot_folder,NULL) || GetLastError()==ERROR_ALREADY_EXISTS;
}
static void screenshot_request(void)
{
    if(g_chiudendo || vm_stato()!=VM_PRONTO || g_screenshot){finestra_avviso("Screenshot unavailable: Android is not ready or a capture is running.",g_screenshot);return;}
    wchar_t target[MAX_PATH],adb_wide[MAX_PATH];char adb[MAX_PATH],utf8[MAX_PATH*3];SYSTEMTIME now;
    GetLocalTime(&now);adb_percorso(adb,sizeof(adb));
    if(!screenshot_folder() || !MultiByteToWideChar(CP_ACP,0,adb,-1,adb_wide,MAX_PATH) ||
       !WideCharToMultiByte(CP_UTF8,0,adb_wide,-1,utf8,sizeof(utf8),NULL,NULL) ||
       swprintf(target,MAX_PATH,L"%ls\\Habumi-%04u%02u%02u-%02u%02u%02u-%llu.png",g_screenshot_folder,
        now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,(unsigned long long)GetTickCount64())<0){
        finestra_avviso("Screenshot folder could not be prepared.",false);return;
    }
    if(!screenshot_start(utf8,g_c.porta_adb,target)){finestra_avviso("Screenshot could not be started.",false);return;}
    g_screenshot=true;finestra_avviso("Saving screenshot...",true);
    if(!SetTimer(finestra_handle(),UI_CONTROLLI_TIMER,50,ui_controlli_timer)){
        screenshot_stop();g_screenshot=false;finestra_avviso("Screenshot cancelled: polling timer unavailable.",false);
        registro_riga(REG_GUSCIO,"screenshot: polling timer unavailable; capture cancelled");
    }
}

static void ui_accoda(ComandoUi tipo, int valore)
{
    if (g_chiudendo || vm_stato() != VM_PRONTO) {
        registro_riga(REG_GUSCIO, "controls: Android is not ready or the shell is closing");
        return;
    }
    if (comandi_accoda(&g_c, tipo, valore)) {
        comandi_passo();
        if (comandi_in_corso() && !SetTimer(finestra_handle(), UI_CONTROLLI_TIMER, 50, ui_controlli_timer)) {
            registro_riga(REG_GUSCIO, "controls: cannot start polling timer; queued controls cancelled");
            comandi_annulla();
        }
    }
}

static void guscio_messaggio(UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_APP + 1) {
        if(file_export_busy()){
            wchar_t root[MAX_PATH];GetCurrentDirectoryW(MAX_PATH,root);
            file_export_open(finestra_handle(),root,g_c.porta_adb);
            finestra_avviso("Wait for the file export to finish before closing Android.",false);
            return;
        }
        /* User requested close. The decision (which action for which state)
         * lives in vm_azione_chiusura: we only execute it here, see vm.c for
         * each state's rationale -- especially the Critical Blocker this
         * extraction fixes (closing during VM_SPEGNIMENTO must no longer kill
         * immediately).
         *
         * Raise g_chiudendo IMMEDIATELY, before deciding: a
         * GUSCIO_MSG_VARIANTE_PRONTA arriving past this point (the download
         * thread does not know close began) must neither reopen the VM nor
         * rewrite config.txt -- see variante_richiedi. */
        g_chiudendo = true;
        /* Cancellation must reach the network thread TOO, and immediately:
         * only the window thread checks g_chiudendo, and between here and
         * leaving the message loop sit the seconds of clean VM shutdown --
         * during which a 1.17 GB download would keep streaming only to be
         * thrown away. variante_ferma raises it again at the end anyway: here
         * we only buy a head start, which is all that separates an instant
         * close from a waiting one. */
        InterlockedExchange(&variante_annulla, 1);
        switch (vm_azione_chiusura(vm_stato())) {
        case CHIUSURA_SPEGNI:
            finestra_fase("shutdown", "in progress");
            finestra_bottoni(false);
            vm_avvia_spegnimento();
            break;

        case CHIUSURA_ATTENDI:
            /* A shutdown is already running: do NOTHING here. Killing or
             * restarting it would cut guest power mid reboot -p on
             * cache=writeback data.img -- the Critical Blocker. Ignoring is
             * safe: VM_SPEGNIMENTO_MS in vm_passo forces exit before its
             * deadline anyway. */
            registro_riga(REG_GUSCIO, "shutdown already running, "
                          "waiting (further close clicks ignored)");
            break;

        case CHIUSURA_DURA:
            /* Log WHY only in the two states where hard exit is unavoidable
             * rather than merely convenient: adbd does not exist that early in
             * boot, so nobody can answer a clean shutdown request. In the
             * other states covered by CHIUSURA_DURA (see vm_azione_chiusura)
             * there is no process to kill: a line here would be noise, not
             * info. */
            if (vm_stato() == VM_AVVIA || vm_stato() == VM_ATTESA_KERNEL) {
                registro_riga(REG_GUSCIO, "HARD close: adbd does not exist "
                              "yet in the first seconds of boot, "
                              "there is nobody to ask for a clean "
                              "shutdown");
            }
            vm_chiudi();
            guscio_chiudi_finestra();
            break;
        }
        return;
    }
    /* THE TWO SHARED-CLIPBOARD DIRECTIONS, here for two different reasons.
     * fin_wndproc forwards the first because WM_CLIPBOARDUPDATE must not do
     * slow work, like every other branch there; the SERVER thread posts the
     * second because SetClipboardData requires the window-owning thread and
     * from another thread does not fail -- it does something different. */
    if (m == GUSCIO_MSG_APPUNTI_HOST) {
        appunti_host_cambiati();
        return;
    }
    if (m == GUSCIO_MSG_APPUNTI_GUEST) {
        appunti_guest_arrivato();
        return;
    }
    /* The download thread (variante_thread_scarica) finished and every step
     * succeeded: ALWAYS apply the switch on the window thread, never the
     * download thread -- see "variant" section header comment for why (vm.c
     * has no lock on its state). */
    if (m == GUSCIO_MSG_VARIANTE_PRONTA) {
        variante_richiedi((VarNome)wp);
        return;
    }
    /* WM_APP+2 rather than WM_COMMAND: WM_COMMAND goes to wndproc, not the
     * queue GetMessage reads, so it would never be seen here. window.c
     * forwards it as WM_APP+2 on purpose -- forwarding instead of pressing
     * keys itself so it does not have to know adb or become the file that
     * knows everything. */
    if (m == WM_APP + 2) {
        switch (LOWORD(wp)) {
        case ID_POWER:   ui_accoda(COMANDO_POWER, 0); break;
        case ID_VOL_SU:  ui_accoda(COMANDO_VOL_SU, 0); break;
        case ID_VOL_GIU: ui_accoda(COMANDO_VOL_GIU, 0); break;
        case ID_HOME:    ui_accoda(COMANDO_HOME, 0); break;
        case ID_BACK:    ui_accoda(COMANDO_BACK, 0); break;
        case ID_RECENTI: ui_accoda(COMANDO_RECENTI, 0); break;
        case ID_RUOTA:   ui_accoda(COMANDO_RUOTA, 0); break;
        case ID_TASTI:
            mappa_menu_mostra((HWND)lp);
            break;
        case ID_VARIANTE:
            variante_menu_mostra((HWND)lp);
            break;
        case ID_DATI:
        case ID_UPDATES:
            if (g_chiudendo) break;
            if(file_export_busy()){
                finestra_avviso("Wait for the file export to finish before opening management tools.",false);break;
            }
            if (vm_stato() != VM_PRONTO && vm_stato() != VM_MORTA && vm_stato() != VM_FALLITA && vm_stato() != VM_USCITO) {
                MessageBoxA(finestra_handle(),"Wait for Android to finish starting before opening data management.","Habumi",MB_OK|MB_ICONINFORMATION);
                break;
            }
            if (vm_viva() && MessageBoxA(finestra_handle(),
                    "Android will shut down normally before the management panel opens. Continue?",
                    "Habumi",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION) != IDYES) break;
            if (g_chiudendo) break;
            g_gestione_dati = true;
            g_gestione_aggiornamento=(int)wp==ID_UPDATES;
            PostMessageA(finestra_handle(),WM_APP+1,0,0);
            break;
        case ID_SETTINGS: {
            char path[MAX_PATH];guscio_percorso_accanto("config.txt",path,sizeof(path));
            settings_open(finestra_handle(),&g_c,path);break;
        }
        case ID_SCREENSHOT:screenshot_request();break;
        case ID_APPS:
            apps_open(finestra_handle(),&g_c);
            SetTimer(finestra_handle(),UI_CONTROLLI_TIMER,50,ui_controlli_timer);
            break;
        case ID_EXPORT:{
            if(g_chiudendo || vm_stato()!=VM_PRONTO){finestra_avviso("Android must be ready before exporting a file.",false);break;}
            wchar_t root[MAX_PATH];GetCurrentDirectoryW(MAX_PATH,root);
            file_export_open(finestra_handle(),root,g_c.porta_adb);break;
        }
        case ID_OPEN_SHOTS:
            if(screenshot_folder())ShellExecuteW(finestra_handle(),L"open",g_screenshot_folder,NULL,NULL,SW_SHOWNORMAL);
            break;
        default: break;
        }
        return;
    }
}

/* --- vendor: unique, not a variant, has no /data ------------------------
 *
 * See VarStato.vendor in variants.h for why it is outside VarNome. Here is the
 * HOW: downloaded once if missing, BEFORE opening the VM and at the same spot
 * where main() creates /data a few lines below -- NEVER through the variant
 * menu (variante_menu_mostra above): it is not a user choice, it is a missing
 * prerequisite.
 *
 * HAS ITS OWN THREAD, like variant download -- and this fix replaces a WRONG
 * comment that used to sit right here. It claimed: "this block runs BEFORE the
 * message loop starts pumping, so nobody exists yet to ask cancel", to
 * justify a SYNCHRONOUS download on the window thread. FALSE, verifiable from
 * the rest of the shell: finestra_apri creates the window, arms a 500 ms
 * SetTimer, and calls ShowWindow (window.c) LONG BEFORE this point (between
 * calling it and calling vendor_prepara there is no DestroyWindow). By now the
 * window ALREADY EXISTS AND IS VISIBLE, with a real message queue: what was
 * missing was not the window, it was someone pumping it. Windows does not
 * check for a "cancel" button: it marks "not responding" any window whose
 * queue goes undrained for a few seconds, and with ~74 MB on a slow link that
 * meant minutes of "Habumi.exe not responding" on FIRST launch -- the
 * product's first impression.
 *
 * Synchronous extraction of runtime/empty-data.zip a few lines below is NOT
 * the same thing and should not be copied as a model for cases like this: it
 * is local I/O on 4 MB, under a second. This is networking, with no upper
 * bound.
 *
 * THE FIX: vendor_thread_scarica runs manifest, download, extraction, and
 * state write on its own thread -- same shape as variante_thread_scarica above
 * -- and vendor_attendi on the window thread waits for it ALTERNATING
 * MsgWaitForMultipleObjects with draining the message queue: the window stays
 * alive and progress (lines vendor_avanzamento logs) keeps appearing in the
 * panel, just like during a variant download. If the user closes the window
 * then, see vendor_attendi and vendor_prepara: vm_apri() has not been called
 * yet, so vm_stato() is VM_PREPARA, WM_APP+1 picks CHIUSURA_DURA
 * (vm_azione_chiusura in vm.c) and destroys the window as usual -- here we
 * just stop pumping it and do not open the VM afterward.
 *
 * IF NETWORK IS MISSING AND VENDOR IS ABSENT, report that first run needs a
 * connection and do not try to open the VM: a -drive on a missing file causes
 * the familiar "kernel hung", a false diagnosis that already wasted time once
 * (see vendor_prepara). */
#define VENDOR_IMMAGINE "guest/images/android/vendor.img"

/* Manifest at a fixed URL, like the two variant ones
 * (VARIANTE_URL_MANIFESTO_BASE above) but under a different subpath:
 * "vendor/waydroid_arm64_only/", WITHOUT the "lineage/" segment that system
 * and system-gapps have -- verified 09/08/2026 (.superpowers/sdd/rl-vincoli.md)
 * by actually downloading this manifest and reading its MAINLINE 20260403
 * entry. The ARCHIVE URL has no fixed base here: as with variants (see
 * VARIANTE_URL_MANIFESTO_BASE), it is read from the entry's "url" field --
 * that subpath without "lineage/" just proved reconstructing it from a base
 * shared with variants would have failed. */
#define VENDOR_URL_MANIFESTO \
    "https://raw.githubusercontent.com/waydroid/OTA/" WAYDROID_OTA_REVISION \
    "/vendor/" \
    "waydroid_arm64_only/MAINLINE.json"

/* Raised when the user closes the window while downloading vendor (see
 * vendor_attendi below): same principle and reason as variante_annulla above
 * -- window thread writes it, vendor_thread_scarica reads it, and volatile
 * stops caching in a register without acting as a barrier, hence the same
 * InterlockedExchange/InterlockedCompareExchange. Its OWN flag rather than
 * reusing variante_annulla: two different threads started at different points
 * in startup (this BEFORE variante_classifica_avvia), and merging them under
 * one name would couple this section to state it does not own. */
static volatile LONG vendor_annulla;

static bool vendor_annullato(void)
{
    return InterlockedCompareExchange(&vendor_annulla, 0, 0) != 0;
}

/* Progress callback for vendor download: same shape as variante_avanzamento
 * above (one log line per 5 percentage points, not every block). NOW checks
 * cancellation: the old comment claimed "no thread can ask yet here", yet this
 * very fix moves the download onto its own thread (see section header comment)
 * -- from here on closing the window during vendor download must stop it, just
 * like a variant. */
static int vendor_percento_ultimo = -5;

static bool vendor_avanzamento(uint64_t fatti, uint64_t totali, void *dato)
{
    int percento = totali ? (int)((fatti * 100) / totali) : 0;

    (void)dato;
    if (percento >= vendor_percento_ultimo + 5) {
        char taglia_fatti[32];
        char taglia_totali[32];

        rilascio_taglia(taglia_fatti, sizeof(taglia_fatti), (long long)fatti);
        rilascio_taglia(taglia_totali, sizeof(taglia_totali),
                        (long long)totali);
        registro_riga(REG_GUSCIO, "vendor: downloading -- %s of %s (%d%%)",
                      taglia_fatti, taglia_totali, percento);
        vendor_percento_ultimo = percento;
    }
    return !vendor_annullato();
}

/* Extracts "vendor.img" from archivio into a temp folder NEXT TO
 * immagine_finale and moves it there -- same scheme as
 * variante_estrai_immagine above (dati_cartella_temp/dati_comando_estrai/
 * dati_sposta_con_riprova, data.c's pure and non-pure functions), without the
 * cancel loop that one has: running on vendor_thread_scarica instead of the
 * window thread (see section header comment), this wait no longer blocks the
 * window -- and the vendor archive is ~74 MB, not the 1.6-2.6 GB of a system
 * image: extracting it is a LOCAL operation of a few seconds, not unbounded
 * networking. Waits on tar.exe with WaitForSingleObject(INFINITE), just as
 * dati_crea_se_manca does for data.img, for the same reason.
 *
 * flag_move is 0, not MOVEFILE_REPLACE_EXISTING: vendor_thread_scarica calls
 * this only when immagine_finale does not exist yet (same premise as
 * dati_crea_se_manca). */
static bool vendor_estrai(const char *archivio, const char *immagine_finale,
                          char *errore, size_t errore_n)
{
    char cartella_temp[MAX_PATH];
    char comando[2 * MAX_PATH + 32];
    char estratto[MAX_PATH];
    DWORD errore_dir;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD esito_processo;

    errore[0] = '\0';

    if (SearchPathA(NULL, "tar.exe", NULL, 0, NULL, NULL) == 0) {
        snprintf(errore, errore_n,
                "Cannot extract %s: tar.exe was not found. Windows 11 "
                "includes it in System32", archivio);
        return false;
    }
    if (!dati_cartella_temp(cartella_temp, sizeof(cartella_temp),
                            immagine_finale)) {
        snprintf(errore, errore_n,
                "The temporary folder path for %s is too "
                "long", immagine_finale);
        return false;
    }
    if (snprintf(estratto, sizeof(estratto), "%s\\vendor.img", cartella_temp)
        >= (int)sizeof(estratto)) {
        snprintf(errore, errore_n,
                "The extracted file path in %s is too long",
                cartella_temp);
        return false;
    }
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
                "The extraction command for %s does not fit in the buffer", archivio);
        DeleteFileA(estratto);
        RemoveDirectoryA(cartella_temp);
        return false;
    }

    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, comando, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        snprintf(errore, errore_n,
                "Cannot start tar.exe to extract %s (%lu)", archivio,
                GetLastError());
        DeleteFileA(estratto);
        RemoveDirectoryA(cartella_temp);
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
        DeleteFileA(estratto);
        RemoveDirectoryA(cartella_temp);
        return false;
    }

    {
        DWORD ultimo_errore = 0;
        int tentativi = 0;

        if (!dati_sposta_con_riprova(estratto, immagine_finale, 0, "vendor",
                                     &ultimo_errore, &tentativi)) {
            snprintf(errore, errore_n,
                    "Extracted %s but cannot move it to %s after %d "
                    "attempts (%lu)", estratto, immagine_finale, tentativi,
                    (unsigned long)ultimo_errore);
            DeleteFileA(estratto);
            RemoveDirectoryA(cartella_temp);
            return false;
        }
    }
    DeleteFileA(estratto);
    RemoveDirectoryA(cartella_temp);
    return true;
}

/* Outcome of vendor_thread_scarica, read by vendor_prepara ONLY after
 * vendor_attendi waited for the thread to finish (WaitForSingleObject returned
 * WAIT_OBJECT_0, never on timeout): that wait is already a barrier -- joining
 * a thread synchronizes with everything it wrote before exiting, the same
 * guarantee letting appunti_ferma and variante_ferma close handles right after
 * -- so these two fields need neither volatile nor Interlocked: one thread
 * writes them, and readers inspect them only once written and published. */
static bool vendor_esito_ok;
static bool vendor_esito_serve_rete;

/* Manifest, download (verified inside scarica_file), extraction, move, state
 * line -- on its own thread, like variante_thread_scarica above and for the
 * same reason (see section header comment). Reuses the same variant-selector
 * helpers (var_manifesto_piu_recente, scarica_testo, scarica_file,
 * var_stato_leggi/scrivi).
 *
 * Called ONLY by vendor_prepara, and only when VENDOR_IMMAGINE does not exist
 * yet -- that check, needing no network or thread, stays in vendor_prepara.
 * Writes outcome into vendor_esito_ok/vendor_esito_serve_rete (see comment
 * above them) instead of returning it: CreateThread expects DWORD WINAPI
 * (LPVOID), not bool. */
static DWORD WINAPI vendor_thread_scarica(LPVOID arg)
{
    char errore[512];
    char archivio_percorso[MAX_PATH];
    char cartella[MAX_PATH];
    char taglia[32];
    char avviso[256];
    static char manifesto[65536];
    VarStato stato;
    VarVoce voce;
    int riga_err = 0;

    (void)arg;
    vendor_esito_ok = false;
    vendor_esito_serve_rete = false;

    registro_riga(REG_GUSCIO, "vendor: %s is missing, checking the manifest",
                  VENDOR_IMMAGINE);
    if (!scarica_testo(VENDOR_URL_MANIFESTO, manifesto, sizeof(manifesto),
                       errore, sizeof(errore))) {
        registro_riga(REG_GUSCIO, "vendor: manifest unreachable: %s",
                      errore);
        vendor_esito_serve_rete = true;
        return 0;
    }
    /* FIRST CANCELLATION GATE, as in variante_thread_scarica: fetching the
     * manifest takes seconds while vendor_attendi is already pumping the
     * window -- WM_CLOSE can arrive before the download proper starts. */
    if (vendor_annullato()) {
        registro_riga(REG_GUSCIO, "vendor: download cancelled before "
                      "it started");
        return 0;
    }
    if (!var_manifesto_piu_recente(manifesto, strlen(manifesto), &voce,
                                   errore, sizeof(errore))) {
        registro_riga(REG_GUSCIO, "vendor: manifest unreadable: %s", errore);
        return 0;
    }

    /* BUILD CHECK: warn and proceed, do not block -- a new vendor is still
     * better than no vendor (see var_vendor_build_avviso in variants.c). */
    if (var_vendor_build_avviso(voce.datetime, avviso, sizeof(avviso))) {
        registro_riga(REG_GUSCIO, "vendor: %s", avviso);
    }

    variante_cartella_di(VENDOR_IMMAGINE, cartella, sizeof(cartella));
    snprintf(archivio_percorso, sizeof(archivio_percorso), "%s%s", cartella,
             voce.file);
    /* voce.url is the REAL address read from the manifest, no longer
     * reconstructed: see VENDOR_URL_MANIFESTO above and VarVoce.url in
     * variants.h. */
    rilascio_taglia(taglia, sizeof(taglia), (long long)voce.byte);

    registro_riga(REG_GUSCIO, "vendor: downloading %s (%s)", voce.file, taglia);
    vendor_percento_ultimo = -5;
    if (!scarica_file(voce.url, archivio_percorso, voce.sha256, voce.byte,
                      vendor_avanzamento, NULL, errore, sizeof(errore))) {
        registro_riga(REG_GUSCIO, "vendor: download failed: %s", errore);
        vendor_esito_serve_rete = true;
        return 0;
    }
    /* SECOND GATE: cancellation may have arrived at the very end of download,
     * as in variante_thread_scarica. */
    if (vendor_annullato()) {
        registro_riga(REG_GUSCIO, "vendor: downloaded, but the cancellation "
                      "arrived: not extracting. The archive stays on disk and "
                      "will not be downloaded again next time");
        return 0;
    }
    registro_riga(REG_GUSCIO, "vendor: %s downloaded and verified, extracting",
                  voce.file);

    if (!vendor_estrai(archivio_percorso, VENDOR_IMMAGINE, errore,
                       sizeof(errore))) {
        registro_riga(REG_GUSCIO, "vendor: extraction failed: %s", errore);
        return 0;
    }
    if (!DeleteFileA(archivio_percorso)) {
        registro_riga(REG_GUSCIO, "vendor: extracted, but I could not "
                      "delete the archive (%lu): it stays on disk",
                      GetLastError());
    }

    /* State line: re-read instead of starting empty, because at this point in
     * startup (before variante_classifica_avvia) runtime/variants.txt may
     * already hold variant lines that must not be lost. A malformed line is
     * treated as absent, same principle as variante_classifica_tutte above. */
    if (!var_stato_leggi(&stato, "runtime/variants.txt", errore,
                         sizeof(errore), &riga_err)) {
        registro_riga(REG_GUSCIO, "vendor: runtime/variants.txt line %d "
                      "is malformed (%s), treating it as absent", riga_err,
                      errore);
        memset(&stato, 0, sizeof(stato));
    }
    stato.vendor = voce;
    if (!var_stato_scrivi(&stato, "runtime/variants.txt", errore,
                          sizeof(errore))) {
        /* NOT a vendor failure: the image is already in place on disk and
         * vm_verifica_file finds it. Only the state line is missing -- which
         * nothing re-reads for vendor today, unlike variants -- so log it and
         * proceed anyway. */
        registro_riga(REG_GUSCIO, "vendor: extracted and already in place, but "
                      "runtime/variants.txt cannot be written (%s)", errore);
    }

    registro_riga(REG_GUSCIO, "vendor: ready");
    vendor_esito_ok = true;
    return 0;
}

/* Pumps the window's message queue until h -- a download thread started
 * BEFORE vm_apri() was called: today vendor (vendor_attendi below) and the
 * active variant's system.img (variante_prepara_attiva below) -- is signaled,
 * or until the window dies. By this point in startup the window already exists
 * and is visible (see vendor section header comment).
 *
 * ALTERNATES MsgWaitForMultipleObjects (wakes on thread exit OR queued
 * message, whichever comes first) with draining the queue via PeekMessageA: a
 * single GetMessageA/DispatchMessageA would not suffice, because between
 * wakeups the thread could finish with no message signaling it.
 *
 * NOT main()'s MESSAGE LOOP: vm_apri() has not been called yet when this runs,
 * so there is no state machine to step with vm_passo, and WM_TIMER only
 * flushes the log into the panel (finestra_passo) -- everything else simply
 * dispatches, just like messages neither WM_TIMER nor WM_HOTKEY intercept in
 * the real loop.
 *
 * IF THE USER CLOSES THE WINDOW: WM_CLOSE becomes WM_APP+1 (fin_wndproc) and
 * reaches guscio_messaggio -- already hooked by finestra_messaggi_guscio
 * before main() calls either vendor_prepara or variante_prepara_attiva --
 * which picks CHIUSURA_DURA (vm_stato() is still VM_PREPARA, vm_apri() not yet
 * called) and calls guscio_chiudi_finestra: the window is destroyed and
 * WM_DESTROY posts WM_QUIT, which this function sees and returns false.
 *
 * EXTRACTED from a single function (vendor_attendi) that now has TWO callers
 * with TWO different cancellation flags (vendor_annulla for vendor,
 * variante_annulla for the active variant image): the pump loop -- the tricky
 * part, with MsgWaitForMultipleObjects and WM_QUIT/WM_TIMER handling -- is
 * IDENTICAL for both; only the flag raised AFTER changes, and the caller
 * raises it based on our return value. Two identical copies of such a delicate
 * loop would silently diverge on the next fix -- the same reason
 * variante_prepara_attiva CALLS variante_thread_scarica instead of rewriting
 * it.
 *
 * Returns true if h finished ON ITS OWN (common case: nothing left to do).
 * Returns false if the window died meanwhile: no window left to pump, so the
 * caller must raise its OWN cancellation flag and wait on h with a timeout. */
static bool guscio_pompa_attesa(HANDLE h)
{
    MSG msg;

    for (;;) {
        DWORD esito = MsgWaitForMultipleObjects(1, &h, FALSE, INFINITE,
                                                QS_ALLINPUT);

        if (esito == WAIT_OBJECT_0) {
            return true;   /* thread finished, nothing left to do */
        }
        if (esito != WAIT_OBJECT_0 + 1) {
            return true;   /* WAIT_FAILED: fall through to caller's bare wait */
        }
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return false;
            }
            if (finestra_tastiera(&msg)) {
                continue;
            }
            if (msg.message == WM_TIMER && msg.hwnd == finestra_handle() && msg.wParam != UI_CONTROLLI_TIMER) {
                /* NOT vm_passo(): see comment above. */
                finestra_passo();
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
}

/* Waits for h -- vendor_thread_scarica -- while pumping the window
 * (guscio_pompa_attesa above), so progress (lines vendor_avanzamento logs)
 * keeps appearing in the panel and Windows does not mark the window "not
 * responding".
 *
 * IF THE WINDOW DIES while pumping (see guscio_pompa_attesa), raise
 * vendor_annulla so vendor_thread_scarica stops at the next gate or block
 * instead of continuing to download bytes for a gone window, then fall back to
 * a bare wait on the thread. Timeout is VARIANTE_FERMA_MS: SAME constant as
 * variante_ferma for the SAME reason -- vendor_thread_scarica calls the same
 * download.c functions with the same WinHTTP timeouts, so the same math
 * (5+10+30+30+30 = 105 s, covered with margin at 120 s) holds identically. */
static void vendor_attendi(HANDLE h)
{
    if (guscio_pompa_attesa(h)) {
        return;
    }

    InterlockedExchange(&vendor_annulla, 1);
    if (WaitForSingleObject(h, VARIANTE_FERMA_MS) != WAIT_OBJECT_0) {
        registro_riga(REG_GUSCIO, "vendor: the download thread did not "
                      "stop in time (%d s) after the window "
                      "closed, the process exits anyway",
                      VARIANTE_FERMA_MS / 1000);
    }
}

/* Prepares vendor if missing: the on-disk check stays synchronous here (one
 * GetFileAttributesA blocks nothing), while the actual download runs on
 * vendor_thread_scarica -- see section header comment for why.
 *
 * Returns true both when vendor was already on disk and when downloaded
 * successfully: either way the caller can proceed.
 *
 * Returns false when vendor is missing and could not be obtained, OR when the
 * user closed the window while fetching it (see vendor_attendi): in the second
 * case *serve_rete stays false, the VM must not open anyway, and the caller
 * should just exit without showing a message -- no window left to show it on.
 * *serve_rete is raised ONLY when the cause is the network (unreachable
 * manifest or archive): the case where the caller must NOT start the VM (see
 * section header comment). On any other failure (unreadable manifest, missing
 * tar.exe, failed move, ...) *serve_rete stays false, yet vendor is still
 * missing: the caller must not start the VM then either, and the reason is
 * already in the log. */
static bool vendor_prepara(bool *serve_rete)
{
    HANDLE h;

    *serve_rete = false;

    if (GetFileAttributesA(VENDOR_IMMAGINE) != INVALID_FILE_ATTRIBUTES) {
        return true;   /* already on disk: nothing to do, no thread needed */
    }

    InterlockedExchange(&vendor_annulla, 0);
    h = CreateThread(NULL, 0, vendor_thread_scarica, NULL, 0, NULL);
    if (!h) {
        registro_riga(REG_GUSCIO, "vendor: cannot start the download "
                      "thread (%lu)", GetLastError());
        return false;
    }
    vendor_attendi(h);
    CloseHandle(h);

    if (g_chiudendo) {
        /* User closed the window while vendor was preparing (see
         * vendor_attendi): do not open the VM even if the download finished
         * right before the window vanished -- no window left to show boot, nor
         * message loop left to pump it. */
        registro_riga(REG_GUSCIO, "vendor: the window was closed "
                      "during preparation, not opening the VM");
        return false;
    }

    *serve_rete = vendor_esito_serve_rete;
    return vendor_esito_ok;
}

/* Prepares the ACTIVE VARIANT's image if missing, RIGHT AFTER vendor (see call
 * in main()) and in the SAME SPIRIT: the release package ships NO Android
 * images, neither vendor (unique, above) nor the system.img of the variant
 * chosen in config.txt -- that LATTER absence previously had no fix. Unpacking
 * and launching ran straight into vm_verifica_file (vm.c, called by vm_passo),
 * which stopped pointing to build-guest-kernel.sh and build-all.ps1: DEV
 * scripts requiring a dev environment someone unzipping a release does not
 * have -- a dead end disguised as instructions. See also the updated comment
 * in vm.c (vm_passo, VM_PREPARA) for the message this fix finally makes true.
 *
 * DOES NOT REWRITE downloading: CALLS variante_thread_scarica, the SAME thread
 * that runs when the user selects the OTHER variant from the menu (see
 * "variant" section above, especially variante_menu_mostra). That function
 * already does everything -- manifest, newest entry, resumable download,
 * sha256 verification, tar extraction, move with retry, writing variants.txt
 * -- and a second path doing the same things would diverge on the next fix.
 * Only difference from the menu path: there confirmation and space check
 * (variante_conferma) come FIRST; here there is no user to ask "download?" --
 * without this image the package cannot boot anything, so there is no real
 * choice to offer.
 *
 * The "missing?" check is a plain existence GetFileAttributesA, like
 * vendor_prepara: no hash needed here, only whether to download. If the file
 * exists (pinned build in package, or downloaded earlier) nothing is touched --
 * REAL classification with sha256 arrives shortly after via
 * variante_classifica_avvia.
 *
 * WAIT PUMPS THE WINDOW: same scheme as vendor_attendi, using
 * guscio_pompa_attesa (above) for the shared work -- 728 MB (vanilla) or
 * 1.17 GB (gapps) takes minutes, and without pumping Windows marks "not
 * responding". The flag raised if the window dies is variante_annulla, not
 * vendor_annulla: two different threads (see comment on vendor_annulla).
 *
 * v == g_c.variante ALWAYS, so the GUSCIO_MSG_VARIANTE_PRONTA posted by
 * variante_thread_scarica on success does nothing dangerous if dispatched
 * during this pump (can happen: guscio_pompa_attesa dispatches everything
 * except WM_QUIT and window WM_TIMER): its handler variante_richiedi returns
 * immediately on "v == g_c.variante: already active, nothing to do". No need
 * to suppress or intercept that message: existing code makes it harmless.
 *
 * Returns true if the image is ready (already present, or downloaded now).
 * Returns false ONLY when network is needed and missing (*serve_rete raised,
 * same as vendor_prepara), when the user closed the window during download, or
 * on any other failure already logged by variante_thread_scarica: on ALL false
 * outcomes the caller must not open the VM -- a -drive on a missing system.img
 * triggers the familiar false "kernel hung" diagnosis. */
static bool variante_prepara_attiva(bool *serve_rete)
{
    VarNome v = g_c.variante;
    const char *immagine;
    HANDLE h;

    *serve_rete = false;
    var_percorsi(v, &immagine, NULL);
    if (GetFileAttributesA(immagine) != INVALID_FILE_ATTRIBUTES) {
        return true;   /* already on disk: nothing to do, no thread needed */
    }

    registro_riga(REG_GUSCIO, "variant: %s is missing (freshly "
                  "unpacked package, or removed by hand), downloading it before "
                  "opening the VM", immagine);
    InterlockedExchange(&variante_annulla, 0);
    h = CreateThread(NULL, 0, variante_thread_scarica, (LPVOID)(INT_PTR)v, 0,
                     NULL);
    if (!h) {
        registro_riga(REG_GUSCIO, "variant: cannot start the download "
                      "thread (%lu)", GetLastError());
        return false;
    }
    if (!guscio_pompa_attesa(h)) {
        InterlockedExchange(&variante_annulla, 1);
        if (WaitForSingleObject(h, VARIANTE_FERMA_MS) != WAIT_OBJECT_0) {
            registro_riga(REG_GUSCIO, "variant: the download thread for "
                          "the initial image did not stop in time "
                          "(%d s) after the window closed, the "
                          "process exits anyway", VARIANTE_FERMA_MS / 1000);
        }
    }
    CloseHandle(h);

    if (g_chiudendo) {
        /* Same premise as vendor_prepara: no window left to show boot nor
         * message loop to pump it, even if download finished right before the
         * window vanished. */
        registro_riga(REG_GUSCIO, "variant: the window was closed "
                      "while the initial image was downloading, not "
                      "opening the VM");
        return false;
    }

    *serve_rete = variante_esito_serve_rete;
    return variante_esito_ok;
}

int main(int argc, char **argv)
{
    MSG msg;
    VmStato precedente = VM_PREPARA;

    /* BEFORE ANYTHING ELSE TOUCHING A PATH -- even before dpi_dichiara()
     * below, and before branching between --argomenti, --config, and the real
     * window, because all three end up reading or writing a relative path
     * (config.txt via configurazione_risolta, log via registro_apri).
     *
     * FINAL-REVIEW BLOCKER 3, measured by launching the release package with
     * the cwd Explorer imposes on double-click (runtime\bin\, THIS
     * executable's folder): ZERO processes, no window, no QEMU, no log. Images
     * under guest/images/... are relative to cwd (see vm.c), and from
     * runtime\bin\ that is a different folder -- the product exited silently,
     * which on double-click looks like "nothing happens at all".
     *
     * The fix does not remove the cwd dependency (images stay relative): the
     * product satisfies it ITSELF, walking up from its executable to the
     * package root and setting it as cwd instead of requiring callers to do
     * so. See guscio_radice_imposta in adb.c (and its comment in shell.h) for
     * computation and verification.
     *
     * MUST run before registro_apri() (below, and inside modo_argomenti and
     * modo_config): it opens a RELATIVE path (see REG_FILE_DEFAULT in log.c),
     * and if cwd changed later the log would land in the wrong place --
     * silently, the exact bug this block fixes.
     * g_radice_ok/g_radice/g_radice_provato are globals on purpose:
     * radice_registra() reads them right after each registro_apri() in all
     * three entry paths. */
    g_radice_ok = guscio_radice_imposta(g_radice, sizeof(g_radice),
                                        g_radice_provato,
                                        sizeof(g_radice_provato));
    if (!g_radice_ok) {
        /* DO NOT EXIT SILENTLY: that is the exact bug measured today, and a
         * message naming the searched folder matters more than the fix itself.
         * The log is not open yet in any of the three modes, so the only way
         * to report here is a message box -- no product window exists yet, so
         * owner is NULL. */
        char messaggio[MAX_PATH + 256];

        snprintf(messaggio, sizeof(messaggio),
                 "Habumi cannot find its installation.\n\n"
                 "Looked for: %s\n\n"
                 "The package may be incomplete, or "
                 "the executable was moved out of the "
                 "runtime\\bin\\ folder where it belongs.", g_radice_provato);
        MessageBoxA(NULL, messaggio, "Habumi", MB_OK | MB_ICONERROR);
    }

    /* FIRST, not "early": DPI awareness is NOT retroactive on an
     * already-created window, and from here on any branch may open one. Also
     * precedes --argomenti and --config because they read screen scale for
     * scala_guest, and a value read without awareness would be half the truth. */
    dpi_dichiara();

    if (argc > 1 && (!strcmp(argv[1], "--arguments") ||
                     !strcmp(argv[1], "--argomenti"))) {
        return modo_argomenti();
    }
    if (argc > 1 && !strcmp(argv[1], "--config")) {
        return modo_config();
    }
    if (argc > 1 && !strcmp(argv[1], "--storage-status")) {
        int status = profilo_proteggi();
        printf("%s\n", status == 0 ? "available" :
               status == 2 ? "busy" : "recovery required");
        profilo_lock_chiudi();
        return status;
    }

    if(!apps_prepare()){
        MessageBoxA(NULL,"Invalid app launch request or profile path.","Habumi",MB_OK|MB_ICONERROR);return 2;
    }
    if (!istanza_unica()) {
        return 0;
    }

    /* Before config, downloads, or disks: maintenance and startup compete for
     * the same handle, with no gap between check and use. */
    {
        int status = profilo_proteggi();
        if (status) {
            if (status == 3) { gestione_dati_avvia(); return 1; }
            MessageBoxA(NULL, status == 2 ?
                "This profile is in use or undergoing data maintenance.\nClose it or wait for the operation to finish." :
                "Interrupted data maintenance requires recovery.\nRun Manage-Data.ps1 -Operation Recover before starting Android.",
                "Habumi", MB_OK | MB_ICONERROR);
            return 1;
        }
        atexit(profilo_lock_chiudi);
    }

    registro_apri();
    /* RIGHT after opening, before any other line: see radice_registra() for
     * why the order matters. */
    radice_registra();
    /* The log did not exist when dpi_dichiara() ran, so dump the outcome here:
     * a silently failed declaration would produce the same symptom as before
     * (blurry window) without naming the cause. */
    registro_riga(REG_GUSCIO, "%s", dpi_esito());

    /* HYPERVISOR CHECK, carefully placed.
     *
     * AFTER registro_apri() so the reason lands IN THE LOG even if the user
     * dismisses the message box right away: that file is what we ask for in
     * bug reports.
     *
     * BEFORE EVERYTHING ELSE -- before vendor, before active variant, before
     * vm_apri -- going beyond what the spec asked. The spec said "before
     * vm_apri", but on first run 805 MB of downloads sit between registro_apri
     * and vm_apri: checking afterward would make someone download nearly a
     * gigabyte only to learn their PC cannot run the emulator. Check while
     * nothing has been spent yet.
     *
     * We do NOT offer to enable the feature: it modifies system settings, and
     * anyone reaching this point just clicked "Run anyway" on SmartScreen.
     * Asking for elevation right after is the best way to make them quit. The
     * command is shown to copy. */
    {
        HypervEsito hv = hyperv_presente();

        if (hv == HYPERV_NON_SO) {
            registro_riga(REG_GUSCIO, "hypervisor: I could not "
                          "ask Windows -- trying to start "
                          "anyway, because the machine may well work");
        }
        if (hyperv_deve_fermare(hv)) {
            /* \r\n is not a typo: MessageBoxA wants Windows line endings; with
             * bare \n the whole message renders on one line. */
            static const char msg[] =
                "Windows virtualization is missing.\r\n\r\n"
                "This emulator needs the Windows feature\r\n"
                "\"Windows Hypervisor Platform\", which is not enabled.\r\n\r\n"
                "To enable it, open PowerShell AS ADMINISTRATOR and run:\r\n\r\n"
                "    Enable-WindowsOptionalFeature -Online"
                " -FeatureName HypervisorPlatform -All\r\n\r\n"
                "Then REBOOT the computer and start this program again.\r\n\r\n"
                "Note: this is the only thing that needs administrator\r\n"
                "rights, and it is done once.";

            registro_riga(REG_GUSCIO, "hypervisor MISSING: the "
                          "HypervisorPlatform feature is needed, then a reboot. "
                          "NOT starting QEMU, which would exit immediately, and "
                          "downloading nothing.");
            MessageBoxA(NULL, msg, "Habumi -- virtualization is missing",
                        MB_OK | MB_ICONERROR);
            registro_chiudi();
            return 1;
        }
    }

    /* Named event winq signals when the user closes the Android window. Must
     * be created BEFORE launching QEMU: winq opens it by name at init, and if
     * missing falls back to old behavior (immediate qmp_quit), which must keep
     * working for manual QEMU launches. */
    g_chiusura = CreateEventA(NULL, TRUE, FALSE, "HabumiShell.close");
    if (!g_chiusura) {
        registro_riga(REG_GUSCIO, "cannot create the close event "
                      "(%lu): closing the Android window will exit "
                      "hard, as it did before the shell", GetLastError());
    }

    config_default(&g_c);
    /* Next to the EXECUTABLE, not cwd: final-review Blocker 3. Product root
     * was already chosen (or reported missing) at the top of this function
     * before reaching here: see guscio_radice_imposta in adb.c. */
    configurazione_risolta(&g_c);

    if (!finestra_apri(&g_c)) {
        registro_riga(REG_GUSCIO, "cannot open the window (%lu)",
                      GetLastError());
        return 1;
    }

    /* RIGHT after the window and before anything can post: without this line
     * fin_wndproc would receive shell messages with nobody to hand them to --
     * no close, no buttons, no clipboard. Before appunti_avvia and
     * variante_classifica_avvia (which launch posting threads) and before the
     * message loop (the only place WM_CLOSE can arrive from). */
    finestra_messaggi_guscio(guscio_messaggio);
    comandi_schermo_callback(finestra_schermo);
    comandi_rotazione_callback(orientamento_notifica);
    orientamento_schermo_callback(finestra_schermo);

    if (!RegisterHotKey(finestra_handle(), ID_HOTKEY_TASTI,
                        MOD_CONTROL | MOD_ALT, 'T')) {
        /* Not fatal: the button still works. Still log it, or the symptom is
         * "the hotkey does nothing" with no explanation. */
        registro_riga(REG_GUSCIO, "keys: Ctrl+Alt+T already taken by another "
                      "program, the button still works");
    }

    registro_riga(REG_GUSCIO, "Habumi: %d vCPU, %d MB, %dx%d, gl=%s",
                  g_c.vcpu, g_c.memoria, g_c.larghezza, g_c.altezza, g_c.gl);

    /* AFTER finestra_apri and before the VM. After, because the server thread
     * delivers received data to the window and without a window there is
     * nowhere to deliver it. Before the VM, because the guest app connects as
     * soon as Android starts and finding someone already listening saves its
     * first backoff wait.
     *
     * Return value ignored intentionally: appunti_avvia logs the reason itself,
     * and refusing to launch the VM over a broken optional feature would be
     * worse. */
    appunti_avvia(g_c.porta_appunti);

    /* Vendor is prepared HERE if missing, BEFORE /data below and before
     * opening the VM: see "vendor" section header comment for why this exact
     * spot and how downloading runs on its own thread while pumping the window
     * (vendor_attendi).
     *
     * If network is missing and vendor is absent, say so and exit WITHOUT
     * opening the VM: a -drive on a missing guest/images/android/vendor.img
     * gives the familiar false "kernel hung" diagnosis that already wasted
     * time once. Show it in a message box too, not just the log: someone
     * launching for the first time after unzipping lacks the source and build
     * scripts to figure out what is missing from a technical log. If instead
     * the window was closed during download (vendor_prepara returns false with
     * serve_rete false there too), show nothing: no window left to show it on. */
    {
        bool serve_rete = false;

        if (!vendor_prepara(&serve_rete)) {
            if (serve_rete) {
                MessageBoxA(finestra_handle(),
                            "The first run needs an Internet "
                            "connection, to download the Android vendor "
                            "image.\n\n"
                            "Nothing has been lost: whatever was already "
                            "downloaded stays on disk, and starting Habumi "
                            "again picks up from there.\n\n"
                            "Check the connection and "
                            "start Habumi again.", "Habumi",
                            MB_OK | MB_ICONERROR);
            }
            return 1;
        }
    }

    /* ACTIVE VARIANT is prepared HERE if its system.img is missing, RIGHT
     * AFTER vendor above and BEFORE /data below: see variante_prepara_attiva
     * (vendor section) for why this exact spot and how downloading reuses
     * variante_thread_scarica instead of duplicating it.
     *
     * SAME SHAPE as the vendor block above, same reason: the message box
     * appears ONLY when network is needed -- every other failure is already
     * logged by variante_thread_scarica -- and in BOTH cases the VM is not
     * opened: a -drive on a still-missing system.img triggers the familiar
     * false "kernel hung" diagnosis vendor_prepara above already prevents. */
    {
        bool serve_rete = false;

        if (!variante_prepara_attiva(&serve_rete)) {
            if (serve_rete) {
                MessageBoxA(finestra_handle(),
                            "The first run needs an Internet "
                            "connection, to download the system image "
                            "of the chosen variant.\n\n"
                            "Nothing has been lost: whatever was already "
                            "downloaded stays on disk, and starting Habumi "
                            "again picks up from there.\n\nCheck the "
                            "connection and start Habumi again.",
                            "Habumi", MB_OK | MB_ICONERROR);
            }
            return 1;
        }
    }

    /* Chosen variant's /data is created HERE if missing, before opening the
     * VM: initramfs bare-mounts it and stops if it fails (see data.c for why).
     *
     * Do NOT go through var_cosa_manca. That function also checks the system
     * image hash, requiring a file sha256 -- which comes with the downloader,
     * not yet written here. Calling it with sha_del_file == NULL would ALWAYS
     * return VAR_IMPRONTA_SBAGLIATA (see var_cosa_manca in variants.c: "a real
     * file never has that hash" for an unchosen entry), even for vanilla
     * already on disk before this selector existed -- and /data would never be
     * created. So check only the fact THIS decision needs, which
     * var_cosa_manca asks the caller to check anyway: whether the data file
     * exists. */
    {
        const char *dati;
        char errore_dati[256];
        bool creato = false;

        var_percorsi(g_c.variante, NULL, &dati);
        if (!dati_crea_se_manca("runtime/empty-data.zip", dati, &creato,
                                errore_dati, sizeof(errore_dati))) {
            registro_riga(REG_GUSCIO, "%s", errore_dati);
        } else if (creato) {
            registro_riga(REG_GUSCIO, "/data created from "
                          "runtime/empty-data.zip: %s", dati);
        }
    }

    /* On-disk check of both variants starts HERE on its own thread, and from
     * here on the menu only READS it: see variante_classe_pronta for why it is
     * no longer computed when opening the menu.
     *
     * AFTER the /data block above, not before: that block changes what is
     * about to be classified, and swapping them would record a VAR_MANCA_DATI
     * already false the moment it is written.
     *
     * BEFORE vm_apri, so its seconds run inside the two minutes VM boot spends
     * anyway instead of afterward.
     *
     * DECLARED LIMITATION: if someone deletes or replaces an image while the
     * shell runs, this classification does not notice. It refreshes at the end
     * of a download and when /data is created, the only two moments WE change
     * it. */
    variante_classifica_avvia();

    vm_apri(&g_c);

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if(settings_message(&msg))continue;
        if(apps_message(&msg))continue;
        if(file_export_message(&msg))continue;
        if (finestra_tastiera(&msg)) {
            continue;
        }
        if (msg.message == WM_TIMER && msg.hwnd == finestra_handle() && msg.wParam != UI_CONTROLLI_TIMER) {
            VmStato s = vm_passo();
            apps_tick(&g_c,s==VM_PRONTO,g_chiudendo);
            orientamento_tick(&g_c,s==VM_PRONTO,g_chiudendo);

            if (g_chiusura &&
                WaitForSingleObject(g_chiusura, 0) == WAIT_OBJECT_0) {
                ResetEvent(g_chiusura);
                registro_riga(REG_GUSCIO, "the user closed the Android "
                                          "window");
                PostMessageA(finestra_handle(), WM_APP + 1, 0, 0);
            }

            finestra_passo();
            if (s != precedente) {
                switch (s) {
                case VM_ATTESA_ANDROID:
                    finestra_fase("kernel", "started");
                    break;
                case VM_PRONTO:
                    finestra_fase("Android", "ready");
                    finestra_bottoni(true);
                    /* Restore presentation for Android's persisted orientation. */
                    ui_accoda(COMANDO_SINCRONIZZA_ROTAZIONE, 0);
                    /* Density is queued once before subsequent button commands. */
                    if (g_c.densita != 0) { ui_accoda(COMANDO_DENSITA, g_c.densita); }
                    break;
                case VM_FALLITA:
                    finestra_fase("boot", "FAILED");
                    finestra_bottoni(false);
                    /* Except variant: right now is when it matters, and it
                     * does not go through adb. See finestra_bottone_variante. */
                    finestra_bottone_variante(true);
                    break;
                case VM_MORTA:
                    /* Do NOT close: the log is the only place holding the
                     * reason, and closing would take it away. */
                    finestra_fase("QEMU", "exited on its own");
                    finestra_bottoni(false);
                    finestra_bottone_variante(true);
                    break;
                case VM_USCITO:
                    /* TWO reasons can land here: the user closed
                     * (guscio_chiudi_finestra, as always) or the VM stopped on
                     * purpose to switch variant (variante_richiedi asked, see
                     * that section). The second closes NOTHING: it applies the
                     * switch and restarts, just like first launch. */
                    if (variante_riavvio_pendente && !g_chiudendo) {
                        VarNome v = variante_riavvio_a;

                        variante_riavvio_pendente = false;
                        registro_riga(REG_GUSCIO, "variant: the VM has "
                                      "stopped, applying the switch to %s",
                                      var_testo(v));
                        variante_applica(v);
                    } else {
                        /* Here WE asked for exit (or the user closed WHILE the
                         * VM was stopping for an already-started variant
                         * switch -- see g_chiudendo), so the shell is done. */
                        variante_riavvio_pendente = false;
                        guscio_chiudi_finestra();
                    }
                    break;
                default:
                    break;
                }
                precedente = s;
            }
            continue;
        }
        if (msg.message == WM_HOTKEY) {
            if (msg.wParam == ID_HOTKEY_TASTI) {
                mappa_alterna();
            }
            continue;
        }
        /* FROM HERE DOWN THERE IS NO OTHER "if (msg.message == ...)", on
         * purpose: shell messages (WM_APP+1, WM_APP+2, the three GUSCIO_MSG_*)
         * are handled by guscio_messaggio, called from fin_wndproc. See that
         * function's comment: watching them HERE lost them whenever a
         * MessageBoxA or TrackPopupMenu internal loop was pumping, including
         * clean shutdown during Windows shutdown.
         *
         * The two remaining above stay because NO wndproc can deliver them:
         * fin_wndproc consumes WM_TIMER knowing nothing about the state
         * machine, and WM_HOTKEY belongs to the hotkey, not the window.
         * Missing them inside a modal costs one tick and one Ctrl+Alt+T press,
         * not a shutdown. */
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    /* BEFORE registro_chiudi, both of them: the clipboard server thread and
     * the variant threads write to the log, and closing it while one writes
     * hits a closed FILE and EnterCriticalSection on a destroyed section --
     * the same trap that makes registro_chiudi take the lock before destroying
     * it. See variante_ferma for what else was lost when process exit killed
     * the download thread mid-flight.
     *
     * On the normal path QEMU has already exited when we reach here
     * (VM_USCITO, or vm_chiudi() already run by CHIUSURA_DURA), so these waits
     * do not keep any VM alive.
     *
     * IF A WAIT TIMES OUT, DO NOT CALL registro_chiudi -- the safety net
     * beneath the two waits above. A timed-out wait means a thread is still
     * ALIVE and may be inside registro_riga past the "if (!reg_aperto) return;"
     * check OUTSIDE the lock: destroying the critical section now is the same
     * UB the waits exist to avoid, reduced from "always" to "rare" rather than
     * closed. Wait on BOTH, each into its own variable, and only then check
     * the outcome: they are different threads, and skipping the second because
     * the first timed out would leave alive the one we could still join.
     *
     * NOTHING IS LOST skipping it: log.c flushes every line, so the file on
     * disk is already complete, and process exit closes it. Only the farewell
     * line is lost -- a price gladly paid to avoid corrupting the process on
     * exit. */
    {
        bool varianti_ferme = variante_ferma();
        bool appunti_fermi = appunti_ferma();
        bool sessione_fermata = sessione_ferma();
        screenshot_stop();
        orientamento_reset();
        bool apps_stopped=apps_shutdown();

        vm_chiudi();
        if (varianti_ferme && appunti_fermi && sessione_fermata && apps_stopped) {
            registro_chiudi();
            profilo_lock_chiudi();
        }
        if (g_gestione_dati) gestione_dati_avvia();
    }
    return 0;
}
