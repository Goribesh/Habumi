/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-window.c -- the WINDOW THREAD side of the -display winq backend.
 *
 * Holds the window, its thread, the wndproc, and translation of messages into
 * records. Drawing and GL context live in winq-present.c; everything talking
 * to QEMU lives in winq-loop.c.
 *
 * THE RULE OF THIS FILE, NOT MERELY STYLE: THE WNDPROC CALLS NOTHING IN QEMU.
 * It does not take the BQL, does not touch winq.geom, does not call
 * winq_handle_pointer_event. It translates every message into a record, queues
 * it (winq-queue.h), and wakes the main loop, which drains and calls.
 *
 * WHY. Until 04/08/2026 the message pump lived inside winq_tick, a QEMU
 * main-loop timer. A Win32 window belongs to the thread that CREATED it, and
 * that is also where the modal loop runs when Windows enters DefWindowProc as
 * the user grabs a border or title bar: until released, the main loop does
 * not run, the BQL is not released, and the virtual machine is FROZEN.
 * MEASURED: a 23,848 ms stall holding the border and 11,029 ms dragging the
 * window, versus zero stalls at rest across 250 samples.
 *
 * Creating the window on its own thread is all it takes to keep that modal
 * loop off the main loop. That holds only as long as the rule above holds: a
 * wndproc taking the BQL and then entering DefWindowProc would put the bug
 * right back where it was, silently.
 *
 * THE GL CONTEXT IS NOT HERE. It stays on the main loop where it was: that is
 * why this split could be done without reopening cross-thread context sharing,
 * which the host-window spec forbade. MEASURED before writing a line
 * (qemu/probe/sonda-thread.c): SwapBuffers called from the context thread does
 * NOT wait on the window-owning thread while that thread sits in a modal loop
 * -- worst 11.6 ms over 1772 samples.
 *
 * Spec: docs/superpowers/specs/2026-08-04-finestra-thread-proprio-design.md
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/thread.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-control.h"
#include "qemu/error-report.h"
#include "system/system.h"
#include "ui/console.h"
#include "winq.h"
#include "winq-queue.h"

static HPOWERNOTIFY winq_power_notification;
static HPOWERNOTIFY winq_power_callback_notification;
static HPOWERNOTIFY winq_display_notification;
static HMODULE winq_power_library;
static DWORD (WINAPI *winq_power_unregister)(HPOWERNOTIFY);
static bool winq_power_test;
/* MinGW lacks DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS; match the Windows ABI. */
typedef struct {
    ULONG (CALLBACK *callback)(PVOID, ULONG, PVOID);
    PVOID context;
} WinqPowerSubscribe;
static WinqPowerSubscribe winq_power_subscribe;
static const GUID winq_console_display_guid = {
    0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}
};
#include "winq-keymap.h"

WinqState winq;
#include "winq-session.h"

/* Defined at the bottom alongside window creation, and used by wndproc above:
 * the only reason for this forward declaration. Stays static because it is
 * called ONLY from this file -- the main loop no longer calls it directly, it
 * posts WINQ_MSG_DIMENSIONA and lets the window-owning thread run it. */
static void winq_dimensiona_cliente(int w, int h);

/* DPI AWARENESS, and why the three functions are resolved manually.
 *
 * WHY IT IS NEEDED. This machine's screen is 2880x1920. A process that does not
 * declare DPI awareness sees 1440x960 -- MEASURED: GetSystemMetrics returns
 * 1440x960 to an unaware process and 2880x1920 to a per-monitor-v2 process on
 * the same machine at the same instant. Windows lies to the process, the
 * process renders into that space, and the OS scales up 2x: TWO scalings in a
 * row, and the second one blurs. Declaring awareness gives the window real
 * pixels and leaves a single scaling pass done by the GPU with linear
 * filtering on the guest's content.
 *
 * WHY THIS FILE DECLARES THE PROTOTYPES. qemu/osdep.h:81-82 pins _WIN32_WINNT
 * to 0x0602 (Windows 8) for the ENTIRE tree, and mingw-w64 headers hide
 * SetProcessDpiAwarenessContext, GetDpiForWindow, and
 * AdjustWindowRectExForDpi behind NTDDI_VERSION >= WIN10_RS1. VERIFIED by
 * compiling, not deduced: with -D_WIN32_WINNT=0x0602 all three calls fail with
 * "call to undeclared function". Raising _WIN32_WINNT for all of QEMU would
 * be far more invasive than copying files (see
 * qemu/scripts/apply-winq-patches.sh) and would change behavior of code that
 * is not ours. The DPI_AWARENESS_CONTEXT type and its constants are NOT behind
 * that guard (windef.h defines them inside WINAPI_PARTITION_DESKTOP), nor is
 * WM_DPICHANGED (winuser.h, WINVER >= 0x0601): those are reused.
 *
 * WHY GetProcAddress INSTEAD OF DIRECT LINKING, even where a prototype exists:
 * an unresolved user32.dll import makes the loader reject the ENTIRE process
 * before a single line runs. The fallback would not be "blurry" but "does not
 * start". wgl* are runtime-loaded for the same reason; see qemu/WGL.md.
 *
 * WHY NOT A MANIFEST, which would be more robust since it applies before any
 * code runs: it would require touching QEMU's build configuration, whereas
 * today the integration is a file copy plus a two-point patch. Touching less
 * reapplies cleanly to a new QEMU version without surprises. */
/* BOOL, not DPI_AWARENESS_CONTEXT: SetTHREADDpiAwarenessContext returns the
 * previous context. With the wrong type the result would be tested as a
 * pointer, and on AArch64 the upper 32 bits of x0 after a BOOL return are
 * unspecified: a FALSE with garbage in the high half would take the success
 * branch and the log would say the opposite of truth. */
typedef BOOL (WINAPI *WinqFnContesto)(DPI_AWARENESS_CONTEXT);
typedef UINT (WINAPI *WinqFnDpiFinestra)(HWND);
typedef BOOL (WINAPI *WinqFnAdjustPerDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);

static WinqFnDpiFinestra winq_fn_dpi;
static WinqFnAdjustPerDpi winq_fn_adjust;

/* Must be called BEFORE any window exists: the declaration is not retroactive
 * for an already-created window. .early_init runs before winq_create_window,
 * so that is the right spot. */
void winq_dpi_dichiara(void)
{
    HMODULE u = GetModuleHandleA("user32.dll");
    WinqFnContesto imposta;

    if (!u) {
        info_report("winq: user32.dll not reachable (%lu): continuing without "
                    "DPI awareness, the window will stay blurry on a "
                    "scaled screen", GetLastError());
        return;
    }

    /* Resolve both readers regardless: without awareness GetDpiForWindow
     * returns 96, which is the right value for a process Windows is lying to,
     * so callers have no second case to handle. */
    winq_fn_dpi = (WinqFnDpiFinestra)(void *)
        GetProcAddress(u, "GetDpiForWindow");
    winq_fn_adjust = (WinqFnAdjustPerDpi)(void *)
        GetProcAddress(u, "AdjustWindowRectExForDpi");

    imposta = (WinqFnContesto)(void *)
        GetProcAddress(u, "SetProcessDpiAwarenessContext");
    if (!imposta) {
        info_report("winq: SetProcessDpiAwarenessContext is not there (needs "
                    "Windows 10 1703): continuing without DPI "
                    "awareness; the window stays usable but blurry");
        return;
    }
    if (imposta(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        info_report("winq: declared per-monitor-v2, the window will get "
                    "physical screen pixels and there is a single scaling step");
        return;
    }
    /* Fallback covers the function existing yet refusing THAT context: the
     * function and v2 context arrived together in Windows 10 1703, so this
     * branch is not compatibility with an older Windows and does not pretend to
     * be. Three lines and it keeps the window sharp. */
    if (imposta(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE)) {
        info_report("winq: per-monitor-v2 refused, declared system-aware "
                    "as a fallback: the pixels are real, but moving to a "
                    "screen with a different scale will not be followed");
        return;
    }
    {
        DWORD err = GetLastError();

        /* ERROR_ACCESS_DENIED (5): SetProcessDpiAwarenessContext fails this
         * way when the process's awareness was ALREADY set by someone else. In
         * that case the process IS aware, and this message must not be read as
         * "blurry": only another error code means that. */
        if (err == ERROR_ACCESS_DENIED) {
            info_report("winq: no DPI awareness accepted (%lu): "
                        "ERROR_ACCESS_DENIED means it was already set "
                        "by someone else, so the process IS aware, "
                        "not blurry", err);
        } else {
            info_report("winq: no DPI awareness accepted (%lu): "
                        "the window stays usable and blurry as before", err);
        }
    }
}

/* THE SIGNAL TO THE SHELL, and the deadline that makes it safe.
 *
 * OPEN the event by name rather than creating it: creating it would succeed
 * even with no shell, and then we would hide the window waiting for nobody --
 * QEMU alive and invisible, killable only from Task Manager, WORSE than
 * before. Opening fails if the shell is absent, the exact distinction needed. */
static bool winq_segnala_chiusura(void)
{
    HANDLE e = OpenEventA(EVENT_MODIFY_STATE, FALSE,
                          "HabumiShell.close");

    if (!e) {
        return false;
    }
    SetEvent(e);
    CloseHandle(e);
    info_report("winq: close signalled to the shell, waiting for the shutdown "
                "of Android");
    return true;
}


/* FULL-QUEUE WAIT POLICY, and why waiting is the right choice.
 *
 * If the queue is full, the main loop is behind. The two options are drop now
 * or wait for space, and waiting here does NOT carry the cost it would have
 * before this work: it stalls the WINDOW thread, not the main loop, so the VM
 * keeps running. That is the whole point of the split.
 *
 * Dropping silently would repeat the bug this code has already paid for
 * multiple times: an event discarded with no log line looks identical to an
 * event that never arrived, sending debugging inside Android.
 *
 * THE LIMIT EXISTS SO A DEAD MAIN LOOP CANNOT MAKE THE WINDOW UNCLOSABLE.
 * After one hundred milliseconds we drop and count: the window stays
 * responsive (degraded) instead of frozen. The 100 ms figure is also a choice
 * rather than a measurement -- if the queue actually fills, the log will say
 * so and give us a number to look at. */
#define WINQ_ATTESA_MAX_MS 100

static void winq_accoda(const WinqRec *r)
{
    int atteso;

    for (atteso = 0; atteso < WINQ_ATTESA_MAX_MS; atteso++) {
        if (winq_coda_metti(r)) {
            winq_sveglia();
            return;
        }
        Sleep(1);
    }
    winq_coda_conta_scarto();
    /* warn_report_once rather than warn_report: if the queue fills, it fills
     * in bursts, and a thousand identical lines would bury what follows. The
     * total stays in winq_coda_scartati(), reported by the drain when it
     * changes. */
    warn_report_once("winq: queue full for over %d ms, window event "
                     "dropped. The main loop is behind.",
                     WINQ_ATTESA_MAX_MS);
}

/* The window thread waits for an acknowledgment, never takes QEMU's BQL.
 * Separate event handles keep a late consumer safe after the bounded wait.
 * A timeout is diagnostic evidence that the sleep interval was not covered. */
static void winq_accoda_power(bool suspend)
{
    WinqRec r = { .tipo = suspend ? WINQ_REC_HOST_SUSPEND : WINQ_REC_HOST_RESUME };
    HANDLE ack = NULL, consumer_ack = NULL;
    int waited;

    if (suspend) {
        ack = CreateEvent(NULL, TRUE, FALSE, NULL);
        if (!ack || !DuplicateHandle(GetCurrentProcess(), ack,
                                    GetCurrentProcess(), &consumer_ack,
                                    0, FALSE, DUPLICATE_SAME_ACCESS)) {
            if (ack) { CloseHandle(ack); }
            error_report("winq/power: suspend acknowledgment allocation failed");
            return;
        }
        r.power_ack = (uint64_t)(uintptr_t)consumer_ack;
    }
    for (waited = 0; waited < WINQ_ATTESA_MAX_MS; waited++) {
        if (winq_coda_metti(&r)) {
            winq_sveglia();
            if (ack) {
                DWORD result = WaitForSingleObject(ack, 1500);
                if (result == WAIT_OBJECT_0) {
                    info_report("winq/power: suspend handler acknowledged before returning to Windows");
                } else {
                    error_report("winq/power: suspend acknowledgment timed out or failed; host sleep is not protected");
                }
                CloseHandle(ack);
            }
            return;
        }
        Sleep(1);
    }
    if (consumer_ack) { CloseHandle(consumer_ack); }
    if (ack) { CloseHandle(ack); }
    winq_coda_conta_scarto();
    error_report("winq/power: power event dropped after queue timeout; host sleep is not protected");
}

/* May run on a Windows worker thread: queue only, never call QEMU/BQL. */
static ULONG CALLBACK winq_power_callback(PVOID context, ULONG type, PVOID setting)
{
    (void)context;
    (void)setting;
    if (!winq_power_test) {
        return ERROR_SUCCESS;
    }
    info_report("winq/power: callback event 0x%lx", type);
    if (type == PBT_APMSUSPEND) {
        winq_accoda_power(true);
    } else if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) {
        winq_accoda_power(false);
    }
    return ERROR_SUCCESS;
}

static void winq_power_display_setting(const POWERBROADCAST_SETTING *setting)
{
    DWORD state;
    if (!setting || memcmp(&setting->PowerSetting, &winq_console_display_guid,
                           sizeof(GUID))) {
        return;
    }
    if (setting->DataLength != sizeof(state)) {
        error_report("winq/power: invalid console display notification size");
        return;
    }
    memcpy(&state, setting->Data, sizeof(state));
    info_report("winq/power: console display state %lu (0=off, 1=on, 2=dim); diagnostic only",
                state);
}

/* The four helpers that construct a record.
 *
 * They exist because wndproc calls them from twelve branches, and repeating
 * memset twelve times is how one field stays dirty in ONE branch -- a bug that
 * appears on one gesture and not the others. */
static void winq_accoda_puntatore(uint32_t id, int x, int y, int tocco,
                                  bool pos_valida)
{
    WinqRec r;

    memset(&r, 0, sizeof(r));
    r.tipo = WINQ_REC_PUNTATORE;
    r.id = id;
    r.x = x;
    r.y = y;
    r.tocco = tocco;
    r.pos_valida = pos_valida;
    winq_accoda(&r);
}

static void winq_accoda_tasto(WPARAM vk, LPARAM info, bool premuto)
{
    WinqRec r;

    memset(&r, 0, sizeof(r));
    r.tipo = WINQ_REC_TASTO;
    r.vk = (uint64_t)vk;
    r.info = (int64_t)info;
    r.premuto = premuto;
    winq_accoda(&r);
}

static void winq_accoda_semplice(int tipo)
{
    WinqRec r;

    memset(&r, 0, sizeof(r));
    r.tipo = tipo;
    winq_accoda(&r);
}

/* A size ALWAYS carries an "expose" with it: content did not change, yet the
 * rectangle it draws into did, and without a redraw resizing an idle guest
 * would leave the old image with the wrong bars until the guest produces a new
 * frame. Same role as SDL_WINDOWEVENT_EXPOSED -> sdl2_redraw in ui/sdl2.c. */
static void winq_accoda_dimensione(int w, int h)
{
    WinqRec r;

    memset(&r, 0, sizeof(r));
    r.tipo = WINQ_REC_DIMENSIONE;
    r.w = w;
    r.h = h;
    winq_accoda(&r);
    winq_accoda_semplice(WINQ_REC_ESPONI);
}

/* THE KEY MAP (keyboard -> touch), see winq-keymap.h.
 *
 * The map lives ONLY on this thread: no lock, because all keys arrive here
 * (WM_KEYDOWN/UP) and no other thread touches it. Commands from the main loop
 * arrive as POSTED messages (WINQ_MSG_MAPPA_*, see winq.h), so they run on
 * this same thread when the message pump pulls them: not a cross-thread call,
 * just a message like any other. */
static Mappa *winq_mappa;
static bool   winq_mappa_accesa;

/* Learn-mode state. SEPARATE from the module's internal state (m->imp_attivo,
 * private in winq-keymap.c) because this file must know BEFORE calling the
 * module which path to take on WM_KEYDOWN or WM_LBUTTONDOWN: asking the module
 * would require exposing imp_attivo, which the module intentionally keeps
 * private so nothing outside mappa_impara_tasto and mappa_impara_punto depends
 * on it. winq_mappa_impara_percorso is the second half of an ownership
 * transfer: it arrives with WINQ_MSG_MAPPA_IMPARA (g_strdup from winq-loop.c),
 * but the message is consumed immediately while learn mode stays open across
 * multiple events (a key, then a click; two clicks for the joystick) -- so the
 * string is copied here and freed only when learn mode closes, via mappa_salva
 * or cancellation. */
static bool            winq_mappa_impara_attiva;
static MappaImparaTipo winq_mappa_impara_tipo;
static char            *winq_mappa_impara_percorso;

/* On/off state to restore when learn mode finishes.
 *
 * THE SHELL OWNS THIS STATE (spec section 10), for the reason written there:
 * if winq decided on its own, button and reality would drift apart. Earlier
 * this set "winq_mappa_accesa = true" after a successful learn: with the map
 * OFF, after learning the keyboard got translated while the button said off,
 * and Ctrl+Alt+T turned on instead of off -- requiring two presses. Saving and
 * restoring needs no return channel to the shell: entering learn mode is the
 * only thing that turned the map off, and leaving restores what was there. */
static bool            winq_mappa_accesa_prima_impara;

/* Converts a position in per mille of client area into client coordinates.
 *
 * Per mille of the CLIENT AREA rather than the guest surface: the queued
 * record is then identical to a real finger placed there, and the main loop
 * applies the same conversion. No double conversion, no accumulating rounding.
 *
 * THE ARITHMETIC LIVES IN THE PURE MODULE (mappa_pm_a_px / mappa_px_a_pm):
 * there we can test without a VM that pixel->permille->pixel returns within
 * one pixel, as spec section 13 requires and which was untrue while both
 * conversions lived here and truncated. Only reading the client area remains
 * here, the one part requiring Windows. */
static void winq_mappa_pm_a_cliente(HWND h, int32_t x_pm, int32_t y_pm,
                                    int *x, int *y)
{
    RECT c;

    GetClientRect(h, &c);
    *x = mappa_pm_a_px(x_pm, c.right - c.left);
    *y = mappa_pm_a_px(y_pm, c.bottom - c.top);
}

/* Inverse of winq_mappa_pm_a_cliente, for the learn-mode click.
 *
 * The empty-client-area guard (minimized window, or zero size) lives inside
 * mappa_px_a_pm: without it, division by zero. Not expected in learn mode --
 * which clicks on a visible window -- but this file calls nothing in QEMU and
 * cannot know, so treat it as unavailable data and return zero rather than UB. */
static void winq_mappa_cliente_a_pm(HWND h, int x, int y,
                                    int *x_pm, int *y_pm)
{
    RECT c;

    GetClientRect(h, &c);
    *x_pm = mappa_px_a_pm(x, c.right - c.left);
    *y_pm = mappa_px_a_pm(y, c.bottom - c.top);
}

/* Tells the module the client-area size in pixels.
 *
 * Needed because the joystick radius is in per mille of the SHORT SIDE (spec
 * section 4) while coordinates are in per mille of both sides: without these
 * two measurements the stick is an ELLIPSE, and on 1600x900 "right" moves 192 px
 * while "up" moves 108. See mappa_imposta_proporzioni.
 *
 * Must be called on EVERY client-area change, not only on load: the window
 * resizes and guest rotation changes its aspect ratio, and stale dimensions
 * would silently reopen the ellipse. */
static void winq_mappa_aggiorna_proporzioni(HWND h)
{
    RECT c;

    if (!winq_mappa) {
        return;
    }
    GetClientRect(h, &c);
    mappa_imposta_proporzioni(winq_mappa, c.right - c.left, c.bottom - c.top);
}

static void winq_mappa_accoda_azioni(HWND h, const MappaAzione *az, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        int x = 0, y = 0, tocco;

        switch (az[i].tipo) {
        case MAPPA_AZ_BEGIN:  tocco = WINQ_TOCCO_BEGIN;  break;
        case MAPPA_AZ_UPDATE: tocco = WINQ_TOCCO_UPDATE; break;
        default:              tocco = WINQ_TOCCO_END;    break;
        }
        if (az[i].tipo != MAPPA_AZ_END) {
            winq_mappa_pm_a_cliente(h, az[i].x_pm, az[i].y_pm, &x, &y);
        }
        winq_accoda_puntatore(az[i].id, x, y, tocco,
                              az[i].tipo != MAPPA_AZ_END);
    }
}

/* Returns true if the key was consumed by the map: in that case do NOT forward
 * it to the guest as a key. */
static bool winq_mappa_intercetta(HWND h, WPARAM vk, LPARAM info, bool premuto)
{
    MappaAzione az[MAPPA_AZIONI_MAX];
    int n;

    if (!winq_mappa || !winq_mappa_accesa) {
        return false;
    }
    /* LPARAM bit 30: previous key state. Set means it was already down, i.e.
     * auto-repeat. */
    n = mappa_tasto(winq_mappa, (int)vk, premuto,
                    premuto && (info & (1 << 30)) != 0,
                    az, MAPPA_AZIONI_MAX);
    if (n == 0) {
        /* Zero can mean "not mapped" or "mapped, nothing to do" (e.g. a
         * repeat). In the second case the key is still ours and must not go to
         * the guest, or holding W would type "wwwww" into the game.
         *
         * "premuto &&" is NOT a convenience guard: it is the only thing
         * preventing a STUCK key in the guest. If the map turns ON while W is
         * already held (end of learn mode, picking a profile from the menu),
         * the guest already received KEY_W DOWN as a normal key. On release
         * mappa_tasto returns zero -- nothing changed for the map -- and
         * suppressing that KEYUP would leave W held in the guest FOREVER, with
         * Android auto-repeat on top and no way out. Suppression is only for
         * auto-repeat, which is WM_KEYDOWN; an UP delivered without its DOWN
         * is harmless. Tested in the module:
         * prova_rilascio_dopo_accensione_a_tasto_gia_giu. */
        return premuto && mappa_tasto_e_mio(winq_mappa, (int)vk);
    }
    winq_mappa_accoda_azioni(h, az, n);
    return true;
}

/* Clears only the LOCAL learn-mode state (path and flag), without touching
 * the module. Shared by two callers in different situations relative to the
 * module:
 * - winq_mappa_impara_chiudi below, which FIRST cancels inside the module
 *   because learn mode is mid-way;
 * - WM_LBUTTONDOWN's success branch, where mappa_impara_punto ALREADY closed
 *   learn mode itself (assignment complete): calling mappa_impara_annulla
 *   there too would cancel an assignment that just succeeded instead of just
 *   freeing the local copy of the path. */
static void winq_mappa_impara_azzera(void)
{
    g_free(winq_mappa_impara_percorso);
    winq_mappa_impara_percorso = NULL;
    winq_mappa_impara_attiva = false;
    /* RESTORE the previous state, do not force on: on/off belongs to the
     * shell (spec section 10), and winq changing it on its own is how the
     * button starts lying. Done here rather than in callers because there are
     * three ways out of learn mode -- success, impossibility, cancellation --
     * and restoration must be the same in all three. */
    winq_mappa_accesa = winq_mappa_accesa_prima_impara;
}

/* Closes an open learn mode if any: frees the path received with
 * WINQ_MSG_MAPPA_IMPARA and resets state. Called before opening another one
 * (otherwise the old path leaks) and by WINQ_MSG_MAPPA_CARICA /
 * WINQ_MSG_MAPPA_SPEGNI (otherwise a half-finished learn mode would keep
 * intercepting keys and clicks after the map it targeted was replaced or
 * turned off). */
static void winq_mappa_impara_chiudi(void)
{
    if (!winq_mappa_impara_attiva) {
        return;
    }
    mappa_impara_annulla(winq_mappa);
    winq_mappa_impara_azzera();
}

/* Parses the string received with WINQ_MSG_MAPPA_IMPARA: "<type> <path>",
 * where <type> is "touch" or "joystick" and <path> is everything after the
 * first space (to the end: a path may contain spaces, so do not split with a
 * field-based sscanf).
 *
 * The string is an OWNERSHIP transfer (g_strdup from the poster in
 * winq-loop.c) and must be freed here on EVERY branch, error branches
 * included: otherwise a malformed command leaks memory on every attempt.
 *
 * Takes h for the same reason as WINQ_MSG_MAPPA_CARICA and
 * WINQ_MSG_MAPPA_SPEGNI: it must call winq_mappa_accoda_azioni to release
 * fingers before turning off the map; see comment above
 * "winq_mappa_accesa = false" below. */
static void winq_mappa_gestisci_impara(HWND h, char *arg)
{
    char *spazio = strchr(arg, ' ');
    MappaImparaTipo tipo;
    const char *percorso;

    if (!spazio) {
        error_report("winq: malformed key-map learn command: %s", arg);
        g_free(arg);
        return;
    }
    *spazio = '\0';
    percorso = spazio + 1;

    if (!strcmp(arg, "touch")) {
        tipo = MAPPA_IMPARA_TOCCO;
    } else if (!strcmp(arg, "joystick")) {
        tipo = MAPPA_IMPARA_JOYSTICK;
    } else {
        error_report("winq: unknown key-map learn type \"%s\"", arg);
        g_free(arg);
        return;
    }

    if (!winq_mappa) {
        winq_mappa = mappa_crea();
    }
    /* Learn mode MEASURES the joystick radius from two clicks, and without
     * client-area dimensions it would mix per mille of width and height: the
     * same gesture would yield nearly double the radius depending on
     * direction. See winq_mappa_aggiorna_proporzioni. */
    winq_mappa_aggiorna_proporzioni(h);
    /* Close any unfinished previous learn mode instead of stacking: see
     * comment on winq_mappa_impara_chiudi. Closing it also restores
     * winq_mappa_accesa to what it was before that learn mode, which is why
     * we save the state AFTER this line rather than before: saving before
     * would save the "off" forced by the prior learn mode and lose the real
     * state forever. */
    winq_mappa_impara_chiudi();

    if (!mappa_impara_inizia(winq_mappa, tipo)) {
        /* mappa_impara_inizia returns false WITHOUT entering learn mode when
         * requesting the joystick and one of W, A, S, D is already a touch.
         * Log it instead of ignoring: without this line the user would enter
         * a learn mode that never started, and later clicks would do nothing
         * with nothing saying why. */
        error_report("winq: learn mode not started: the joystick would use a "
                     "key (W, A, S or D) already assigned to a touch");
        g_free(arg);
        return;
    }

    /* Entering learn mode TURNS OFF the map (line below), and turning it off
     * without releasing leaves a stuck finger just as WINQ_MSG_MAPPA_SPEGNI
     * would without this same call: if a mapped key is down when
     * "mappa impara ..." arrives (BEGIN already left for the guest), without
     * releasing winq_mappa_accesa becomes false with NO END, the next
     * WM_KEYUP finds the map off and winq_mappa_intercetta returns false: the
     * key reaches the guest as a letter and the finger stays down until the
     * next load or off command. Same pattern as WINQ_MSG_MAPPA_CARICA and
     * WINQ_MSG_MAPPA_SPEGNI below, on purpose: all three places that turn the
     * map off must release identically.
     *
     * A key still being held cannot re-enter below as an auto-repeat mistaken
     * for the assignment: in the learn-mode WM_KEYDOWN/WM_SYSKEYDOWN branch
     * (below) a WM_KEYDOWN with bit 30 set is dropped BEFORE reaching
     * mappa_impara_tasto, and bit 30 stays set for every repeat of a key held
     * continuously by the OS regardless of when this function runs. Releasing
     * fingers here suffices: no second repeat filter is needed here. */
    {
        /* winq_mappa is never NULL here: mappa_crea() just ran a few lines
         * above if needed, matching WINQ_MSG_MAPPA_CARICA, so no NULL guard,
         * consistent with that branch. */
        MappaAzione az[MAPPA_AZIONI_MAX];
        int n = mappa_rilascia_tutto(winq_mappa, az, MAPPA_AZIONI_MAX);

        winq_mappa_accoda_azioni(h, az, n);
    }
    /* State learn mode must RESTORE when it finishes: see
     * winq_mappa_accesa_prima_impara. */
    winq_mappa_accesa_prima_impara = winq_mappa_accesa;
    winq_mappa_accesa = false;
    winq_mappa_impara_attiva = true;
    winq_mappa_impara_tipo = tipo;
    winq_mappa_impara_percorso = g_strdup(percorso);
    info_report("winq: learn mode started (%s), waiting for %s", arg,
               tipo == MAPPA_IMPARA_TOCCO ? "a key and then a click"
                                          : "two clicks (centre, then edge)");
    g_free(arg);
}

static LRESULT CALLBACK winq_wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        /* winq.geom and swap-chain retry reset are NOT touched here: the drain
         * applies them on the main loop. winq.geom has a single writer -- if
         * two threads wrote it, touch could read half-updated geometry and
         * land tens of pixels off silently. And winq_present_nuova_dimensione
         * touches presentation state, which lives on the other side. */
        winq_accoda_dimensione(LOWORD(lp), HIWORD(lp));
        /* The map lives on THIS thread, so it can be touched lock-free here
         * -- and must be: joystick radius is in per mille of the short side,
         * and stale dimensions turn the stick into an ellipse after the first
         * border drag. See winq_mappa_aggiorna_proporzioni. */
        winq_mappa_aggiorna_proporzioni(h);
        return 0;
    case WM_DPICHANGED: {
        if (winq_session.parent) { return DefWindowProc(h, msg, wp, lp); }
        /* THE WINDOW MOVED TO A MONITOR WITH A DIFFERENT SCALE.
         *
         * lParam carries the SUGGESTED rectangle from Windows: apply that
         * instead of computing our own, because it alone accounts for the
         * relative position between the two monitors.
         *
         * The WM_SIZE that SetWindowPos sends, WHEN it sends one, goes through
         * the branch above: updates winq.geom, raises winq.expose, and resets
         * the retry latch via winq_present_nuova_dimensione(). That path was
         * already paid for by the resize task, and this branch reuses it.
         *
         * "WHEN IT SENDS IT" is not always: if the suggested rectangle already
         * matches the window's size and position, SetWindowPos sends no
         * WM_SIZE and that chain never fires. BELOW WE RE-READ AND QUEUE THE
         * CLIENT AREA ANYWAY, and it is not redundant: SetWindowPos writes the
         * OUTER rectangle, whereas winq.geom holds the CLIENT area, and a DPI
         * change with unchanged outer rectangle changes frame thickness --
         * MEASURED on this machine, frame 16x39 at 96 DPI vs 26x71 at 192.
         * Without re-reading, moving between two monitors whose scales happen
         * to keep the suggested rectangle identical would leave
         * winq.geom.win_w/win_h stale: DRAWING self-corrects (viewport re-reads
         * the surface), yet TOUCH does not, because winq_win_to_guest only
         * knows winq.geom -- symptom: touch shifted by tens of pixels,
         * silently, diagnosable only by comparing draw and touch.
         *
         * winq_accoda_dimensione also brings an "expose", so redrawing does
         * not depend on that case. If WM_SIZE really arrives, the two records
         * coalesce harmlessly: expose is a flag, not a counter, and applying
         * the same size twice is idempotent.
         *
         * LIMITATION, not hidden: this branch CANNOT be truly verified on this
         * machine. It needs a second monitor at a different scale, which does
         * not exist here. You can send WM_DPICHANGED manually with a test
         * rectangle and see geometry applied -- but that is not a real move:
         * Windows does not change the monitor DPI under the window, so
         * GetDpiForWindow keeps returning the same value, and ANGLE swap-chain
         * re-arming on a real transition stays untested. Noted in
         * qemu/HOST-WINDOW.md. */
        const RECT *r = (const RECT *)lp;
        RECT cliente;

        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left,
                     r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        GetClientRect(h, &cliente);
        winq_accoda_dimensione(cliente.right, cliente.bottom);
        info_report("winq: DPI changed to %u, applied the suggested geometry "
                    "%ldx%ld", (unsigned)LOWORD(wp), r->right - r->left,
                    r->bottom - r->top);
        return 0;
    }
    case WM_POWERBROADCAST:
        if (winq_power_test) {
            info_report("winq/power: window event 0x%llx", (unsigned long long)wp);
            if (wp == PBT_POWERSETTINGCHANGE) {
                winq_power_display_setting((const POWERBROADCAST_SETTING *)lp);
            } else if (!winq_power_callback_notification && wp == PBT_APMSUSPEND) {
                winq_accoda_power(true);
            } else if (!winq_power_callback_notification &&
                       (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)) {
                winq_accoda_power(false);
            }
        }
        return TRUE;
    case WM_PAINT: {
        /* BeginPaint/EndPaint instead of just setting the flag: WM_PAINT stays
         * queued until the region is validated, and PeekMessage would pull it
         * every turn -- spinning the message pump forever. */
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        winq_accoda_semplice(WINQ_REC_ESPONI);
        return 0;
    }
    case WM_CLOSE:
        /* WHO SHUTS DOWN, AND WHY NO LONGER US ALONE.
         *
         * Previously this branch called qmp_quit(NULL) -- a hard exit, like
         * ui/gtk.c in gd_window_close(). The flaw is that data.img is mounted
         * cache=writeback: a hard exit is pulling the plug, and Android's data
         * partition can corrupt without anyone noticing.
         *
         * With the shell listening we signal and wait: it tells Android to
         * shut down with "reboot -p" -- measured: serial closes with
         * "reboot: Power down" and QEMU exits on its own in 7 s -- and we do
         * not exit at all, because the guest exits.
         *
         * Without a shell we behave as before: anyone launching QEMU by hand
         * must still be able to close the window. */
        /* WHAT CHANGES WITH THE THREAD. The shell signal and ShowWindow are
         * pure Win32 and stay here on the window-owning thread. The deadline
         * is a QEMU timer and qmp_quit wants the BQL: both belong to the main
         * loop, so we enqueue the signal's OUTCOME and it chooses the path. */
        {
            WinqRec r;

            memset(&r, 0, sizeof(r));
            r.tipo = WINQ_REC_CHIUSURA;
            r.guscio_ha_risposto = winq_segnala_chiusura();
            r.inatteso = false;
            if (r.guscio_ha_risposto) {
                ShowWindow(h, SW_HIDE);
            }
            winq_accoda(&r);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;   /* presentation paints the background, avoid flicker */

    /* Keyboard. WM_SYSKEYDOWN/UP as well as WM_KEYDOWN/UP: the former arrive
     * when Alt is already down (Alt+Tab, Alt+F4, Alt itself), and without
     * catching them the guest would never see those combinations. Translating
     * here and returning 0 (instead of falling through to DefWindowProc) also
     * stops Windows from opening the window's system menu on standalone Alt,
     * which would otherwise steal focus from the guest window. */
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        /* Learn mode for a TOUCH waits for the key to assign before the click:
         * here, not in the active map (winq_mappa_accesa is intentionally off
         * during learn mode, so winq_mappa_intercetta below would return false
         * anyway). The joystick skips this: it always uses W, A, S, D by
         * construction (mappa_impara_punto), with no manual key binding. */
        if (winq_mappa_impara_attiva &&
            winq_mappa_impara_tipo == MAPPA_IMPARA_TOCCO) {
            /* LPARAM bit 30: auto-repeat. Dropped like every other key in this
             * file, or holding it down would call mappa_impara_tasto in a
             * burst -- harmless since it rewrites the same vk, yet useless. */
            if (!(lp & (1 << 30)) && !mappa_impara_tasto(winq_mappa, (int)wp)) {
                warn_report_once("winq: key not valid for learn mode "
                                 "(vk=%u)", (unsigned)wp);
            }
            return 0;
        }
        if (!winq_mappa_intercetta(h, wp, lp, true)) {
            winq_accoda_tasto(wp, lp, true);
        }
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (winq_mappa_impara_attiva &&
            winq_mappa_impara_tipo == MAPPA_IMPARA_TOCCO) {
            /* Release has nothing to do in learn mode -- the key was captured
             * on KEYDOWN -- yet must still be consumed here: skipping
             * winq_accoda_tasto keeps it from ever reaching the guest as a
             * letter. */
            return 0;
        }
        if (!winq_mappa_intercetta(h, wp, lp, false)) {
            winq_accoda_tasto(wp, lp, false);
        }
        return 0;

    /* Window loses focus while keys are down: without this the guest keeps a
     * stuck finger and the game keeps walking on its own. Windows does not
     * send WM_KEYUP for a key released while focus is elsewhere. */
    case WM_KILLFOCUS: {
        MappaAzione az[MAPPA_AZIONI_MAX];
        int n;

        if (winq_mappa) {
            n = mappa_rilascia_tutto(winq_mappa, az, MAPPA_AZIONI_MAX);
            winq_mappa_accoda_azioni(h, az, n);
        }
        return 0;
    }

    /* Wheel. GET_WHEEL_DELTA_WPARAM gives a SIGNED value that on precision
     * touchpads is smaller than 120: accumulation lives in winq_rotella, and
     * the reason for the NULL sender is in that function's comment
     * (winq-input.c). */
    case WM_MOUSEWHEEL: {
        WinqRec r;

        memset(&r, 0, sizeof(r));
        r.tipo = WINQ_REC_ROTELLA;
        r.delta = GET_WHEEL_DELTA_WPARAM(wp);
        winq_accoda(&r);
        return 0;
    }

    /* Touch. WM_POINTER* rather than WM_TOUCH: the WM_POINTER* family carries
     * a per-finger ID without needing RegisterTouchWindow or GetTouchInputInfo,
     * and no registration is needed -- since Windows 8 touch arrives as
     * WM_POINTER* to any window that has not explicitly asked for legacy
     * WM_TOUCH. Declarations are present because qemu/osdep.h:82 pins
     * _WIN32_WINNT to 0x0602.
     *
     * Do NOT use mouse messages promoted from touch: they are a single pointer
     * by construction, losing multitouch, and do not distinguish a finger from
     * a cursor. Mouse-as-finger (Task 7 of the plan) does NOT come through
     * here: it is the WM_LBUTTONDOWN/WM_MOUSEMOVE/WM_LBUTTONUP branch below,
     * kept separate so we neither reopen the pointer-type filter two lines
     * below nor call EnableMouseInPointer (which would merge the two paths and
     * recreate the exact risk that filter guards against). See that branch's
     * comment for details. */
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP: {
        if (msg == WM_POINTERDOWN && winq_session.parent) { SetFocus(h); }
        UINT32 pid = GET_POINTERID_WPARAM(wp);
        POINTER_INFO pi;
        POINT p;
        /* int rather than InputMultiTouchType: from here on the touch type
         * travels as a number inside a record (WINQ_TOCCO_*, winq-queue.h), so
         * QEMU's enum never enters this file. That the three numbers match
         * QEMU's is verified at COMPILE time in winq-loop.c. */
        int t;

        if (!GetPointerInfo(pid, &pi)) {
            /* The pointer is already gone from Windows' structures: no
             * position left to translate.
             *
             * Yet on WM_POINTERUP the finger must lift ANYWAY. Found in final
             * review: falling through to DefWindowProc here means never
             * emitting END, leaving Android convinced the finger is down --
             * the exact bug WM_POINTERCAPTURECHANGED below was added to
             * prevent, which that branch avoids by NOT calling GetPointerInfo,
             * because a release needs no position. The two handlers
             * contradicted each other.
             *
             * winq_handle_pointer_event reuses the slot's last known position,
             * so coordinates passed here are ignored. */
            if (msg == WM_POINTERUP) {
                winq_accoda_puntatore(pid, 0, 0, WINQ_TOCCO_END, false);
                return 0;
            }
            break;
        }

        /* ONLY touch and pen become touch. MEASURED, unexpected: on this
         * machine WM_POINTERUPDATE arrived with POINTER_FLAG_INCONTACT set
         * while nobody touched the screen -- curved, continuous trajectories,
         * clearly not our injections -- reaching the guest as finger drags.
         * They are precision-touchpad (PT_TOUCHPAD) and mouse (PT_MOUSE)
         * pointers, which in the WM_POINTER* family share the same messages as
         * touch.
         *
         * Without this filter the symptom is Android moving on its own, and
         * hunting for it in mapping or slots looks in the wrong place.
         * Mouse-as-finger is an explicit choice with its own criterion (plan
         * Task 7), not a side effect. */
        if (pi.pointerType != PT_TOUCH && pi.pointerType != PT_PEN) {
            if (winq_diag_tocco()) {
                info_report("winq touch: pointer of type %u dropped "
                            "(expected PT_TOUCH=%d or PT_PEN=%d)",
                            (unsigned)pi.pointerType, PT_TOUCH, PT_PEN);
            }
            break;
        }

        if (msg == WM_POINTERDOWN) {
            t = WINQ_TOCCO_BEGIN;
        } else if (msg == WM_POINTERUP) {
            t = WINQ_TOCCO_END;
        } else {
            /* Not every WM_POINTERUPDATE is a dragging finger: a hovering pen,
             * and on some digitizers a nearby finger too, sends updates with
             * POINTER_FLAG_INCONTACT clear. Translating them would drag with a
             * lifted finger -- the opposite symmetric bug to what this task
             * fixes. */
            if (!(pi.pointerFlags & POINTER_FLAG_INCONTACT)) {
                return 0;
            }
            t = WINQ_TOCCO_UPDATE;
        }

        /* ptPixelLocation is in SCREEN coordinates, not window coordinates:
         * without ScreenToClient every touch would land shifted by the
         * window's desktop position, looking like a mapping bug instead of a
         * wrong origin. */
        p = pi.ptPixelLocation;
        ScreenToClient(h, &p);

        /* winq_slot_per_pointer is NO longer called from here: the record
         * carries the raw Windows ID, and slot mapping happens in the drain.
         * That keeps slot state entirely on the main loop instead of touched
         * by two threads. */
        winq_accoda_puntatore(pid, p.x, p.y, t, true);
        return 0;
    }

    case WM_POINTERCAPTURECHANGED:
        /* Pointer capture was taken away (system gesture, taskbar, another
         * window): no WM_POINTERUP will arrive for THIS finger. Without closing
         * the touch here, Android stays convinced the finger is down: same
         * symptom and debugging difficulty as the BTN_TOUCH asymmetry
         * described in winq-input.c.
         *
         * Do not call GetPointerInfo: the pointer may already be gone from
         * Windows' structures, and a release needs no position
         * (winq_handle_pointer_event reuses the last known one). */
        winq_accoda_puntatore(GET_POINTERID_WPARAM(wp), 0, 0, WINQ_TOCCO_END,
                              false);
        return 0;

    /* Mouse as single finger (Task 7). WM_LBUTTONDOWN/WM_MOUSEMOVE/
     * WM_LBUTTONUP, not WM_POINTER*: deliberately separate so we never touch
     * the pointer-type filter above. That filter exists because MEASURED that
     * PT_MOUSE (and PT_TOUCHPAD) on WM_POINTER* causes phantom drags --
     * Android moving on its own -- and the common alternative,
     * EnableMouseInPointer, would route the mouse RIGHT BACK through that
     * branch with the same pointerType, recreating the bug the filter prevents.
     * WM_LBUTTONDOWN, WM_MOUSEMOVE, and WM_LBUTTONUP never hit the filter: no
     * risk of accidentally reopening it.
     *
     * CORE RULE this task must not break: moving the mouse without the button
     * pressed must NEVER become a dragging finger. Hence WM_MOUSEMOVE
     * translates an event ONLY when MK_LBUTTON is set in wParam; without the
     * button, winq_handle_pointer_event is not called, period (not a cosmetic
     * "return 0": literally no call).
     *
     * WINQ_MOUSE_ID is a synthetic ID, never a real Windows pointer ID:
     * Windows allocates those sequentially from small numbers (seen in
     * practice below a few thousand), so 0x7fffffff does not collide in
     * practice. It goes through winq_slot_per_pointer just like a real finger
     * -- that function checks only ID equality -- so the mouse reuses the
     * exact same slot path and winq_handle_pointer_event already verified by
     * touch (37 presses / 37 releases, Task 5): zero new state, zero
     * duplicated translation logic.
     *
     * SetCapture/ReleaseCapture: without capture, releasing the button outside
     * the window rect (drag out while still holding, release outside) would
     * send that WM_LBUTTONUP to the window under the cursor -- not ours -- so
     * this wndproc would never see it and Android would think the finger stayed
     * down forever. Same failure class and fix as WM_POINTERCAPTURECHANGED
     * above for real touch; WM_CAPTURECHANGED is the mouse equivalent, for
     * when capture is taken away by a system gesture (Alt+Tab, modal dialog)
     * while the button is still down. */
#define WINQ_MOUSE_ID 0x7fffffff
    case WM_LBUTTONDOWN:
        if (winq_session.parent) { SetFocus(h); }
        /* Learn-mode click: consume the click instead of injecting it as a
         * finger. Inverse of winq_mappa_pm_a_cliente (see
         * winq_mappa_cliente_a_pm), and skips SetCapture -- no drag to track,
         * just a point. */
        if (winq_mappa_impara_attiva) {
            int x_pm, y_pm;
            char err[128];

            winq_mappa_cliente_a_pm(h, (int)(short)LOWORD(lp),
                                    (int)(short)HIWORD(lp), &x_pm, &y_pm);
            /* THREE outcomes instead of two, because two conflated them: when
             * touches reached MAPPA_TOCCHI_MAX the module closed learn mode
             * and returned false; this branch read it as "needs another click"
             * and left winq_mappa_impara_attiva set. From then on the two
             * states diverged -- clicks went nowhere, map stayed off, no log
             * line -- and the only exit was a shortcut the user has no reason
             * to try. */
            switch (mappa_impara_punto(winq_mappa, x_pm, y_pm)) {
            case MAPPA_ESITO_FATTO:
                /* Assignment COMPLETE (first click for touch, second for
                 * joystick). Write to file and leave learn mode -- EVEN if
                 * mappa_salva fails: learn mode already ended in memory, and
                 * staying in that state silently would be a second bug atop
                 * the first. */
                if (mappa_salva(winq_mappa, winq_mappa_impara_percorso,
                                err, sizeof(err))) {
                    info_report("winq: key map saved to %s",
                                winq_mappa_impara_percorso);
                } else {
                    error_report("winq: map not saved (%s): %s",
                                 winq_mappa_impara_percorso, err);
                }
                /* RADIUS CLAMPING MUST BE REPORTED alongside "saved". The
                 * module applies it silently to avoid writing a joystick it
                 * would then refuse to reload, and the common case is subtle:
                 * a game's stick sits in a CORNER where the allowed max is
                 * small, so the stick works yet "pulls" a different distance
                 * than just traced with the mouse. Without this line the user
                 * would repeat the gesture thinking they got it wrong. */
                {
                    int misurato = 0, usato = 0;

                    if (mappa_impara_raggio(winq_mappa, &misurato, &usato) &&
                        usato != misurato) {
                        warn_report("winq: joystick radius reduced from %d to "
                                    "%d per mille: the circle did not fit "
                                    "in the area", misurato, usato);
                    }
                }
                /* winq_mappa_impara_azzera, NOT winq_mappa_impara_chiudi:
                 * mappa_impara_punto just returned FATTO, meaning the module
                 * ALREADY closed learn mode itself. Calling
                 * winq_mappa_impara_chiudi would also call
                 * mappa_impara_annulla, canceling the assignment that just
                 * succeeded instead of just freeing the local path copy and
                 * restoring on/off state. */
                winq_mappa_impara_azzera();
                break;
            case MAPPA_ESITO_ANCORA:
                /* Learn mode stays open. REPORT what is missing: a click that
                 * does nothing and says nothing looks like a bug, and for a
                 * touch without a key there was no message at all. Which one
                 * is missing is known to this file (it knows the type), not
                 * the module. */
                if (winq_mappa_impara_tipo == MAPPA_IMPARA_TOCCO) {
        info_report("winq: learn mode: press the key to assign FIRST, "
                    "then click the point");
                } else {
                    info_report("winq: learn mode: centre taken, now "
                                "click a point on the edge of the stick");
                }
                break;
            case MAPPA_ESITO_FALLITO:
                /* Module closed learn mode without writing anything. Close it
                 * HERE too, or the two states diverge.
                 *
                 * THE REASON DEPENDS ON TYPE, and giving only one would send
                 * the user hunting on the wrong side: for the joystick a full
                 * map is irrelevant (there is only one joystick and it uses no
                 * touch slots); the failure is a radius that would be zero --
                 * center on the edge, or two clicks on the same point. */
                if (winq_mappa_impara_tipo == MAPPA_IMPARA_JOYSTICK) {
                    error_report("winq: learn mode not finished: the radius "
                                 "of the joystick would be zero (centre on the "
                                 "edge, or two clicks on the same point)");
                } else {
                    error_report("winq: learn mode not finished: the map already has "
                    "%d touch mappings, the maximum",
                                 MAPPA_TOCCHI_MAX);
                }
                winq_mappa_impara_azzera();
                break;
            }
            return 0;
        }
        SetCapture(h);
        winq_accoda_puntatore(WINQ_MOUSE_ID, (int)(short)LOWORD(lp),
                              (int)(short)HIWORD(lp), WINQ_TOCCO_BEGIN, true);
        return 0;
    case WM_MOUSEMOVE:
        if (wp & MK_LBUTTON) {
            winq_accoda_puntatore(WINQ_MOUSE_ID, (int)(short)LOWORD(lp),
                                  (int)(short)HIWORD(lp), WINQ_TOCCO_UPDATE,
                                  true);
        }
        return 0;
    case WM_LBUTTONUP:
        /* THIS BRANCH NEVER LIFTS THE FINGER, AND THAT IS INTENTIONAL.
         *
         * The comment that used to be here said the opposite, and final review
         * disproved it BY COMPILING a Win32 test program: ReleaseCapture()
         * delivers WM_CAPTURECHANGED SYNCHRONOUSLY inside this same call. By
         * the time control returns from the line below, WM_CAPTURECHANGED has
         * already closed the finger, and winq_slot_per_pointer will find the
         * slot freed: it returns INPUT_EVENT_SLOTS_MAX and the next call drops
         * it.
         *
         * Kept anyway in case capture was never acquired -- SetCapture can
         * fail -- because then no WM_CAPTURECHANGED arrives and this becomes
         * the only way out.
         *
         * WHY THE WRONG COMMENT WAS A BUG, NOT A DETAIL: anyone reading
         * WM_CAPTURECHANGED as this branch's safety net and removing it during
         * cleanup would silently break the mouse. The real relationship is the
         * reverse. */
        ReleaseCapture();
        winq_accoda_puntatore(WINQ_MOUSE_ID, (int)(short)LOWORD(lp),
                              (int)(short)HIWORD(lp), WINQ_TOCCO_END, true);
        return 0;
    case WM_CAPTURECHANGED:
        /* See comment above: capture was taken away while the button was down.
         * Do not call GetCapture or inspect lp (the new owner's HWND, not
         * needed here): all we must do is close the mouse finger if one was
         * open. winq_slot_per_pointer with END on an inactive ID returns
         * INPUT_EVENT_SLOTS_MAX and winq_handle_pointer_event drops it, so
         * this branch is harmless even when no drag was in progress. */
        winq_accoda_puntatore(WINQ_MOUSE_ID, 0, 0, WINQ_TOCCO_END, false);
        return 0;

    case WINQ_MSG_DIMENSIONA:
        /* MAIN LOOP ASKS, OWNER EXECUTES. See comment on WINQ_MSG_DIMENSIONA
         * in winq.h: SetWindowPos delivers WM_SIZE SYNCHRONOUSLY to the owning
         * thread, so calling it from the main loop would block whenever the
         * user holds the border -- the bug this work closes, recreated on the
         * rotation path. */
        winq_dimensiona_cliente((int)wp, (int)lp);
        return 0;

    case WINQ_MSG_MAPPA_CARICA: {
        /* lParam is an OWNERSHIP transfer: g_strdup from the poster
         * (winq-loop.c), g_free by the receiver here, on EVERY branch. */
        char *percorso = (char *)lp;
        MappaAzione az[MAPPA_AZIONI_MAX];
        char err[128];
        int riga = 0, n;

        /* An active learn mode makes no sense on a map about to be replaced:
         * close it, or the next click would write to the old path inside a map
         * that is no longer the one the user thought they were editing. */
        winq_mappa_impara_chiudi();

        if (!winq_mappa) {
            winq_mappa = mappa_crea();
        }
        /* Release first: switching maps with a finger down leaves it stuck,
         * because the new map does not know it exists. */
        n = mappa_rilascia_tutto(winq_mappa, az, MAPPA_AZIONI_MAX);
        winq_mappa_accoda_azioni(h, az, n);

        /* After mappa_crea and before using the map: without dimensions the
         * joystick is an ellipse (see winq_mappa_aggiorna_proporzioni).
         * Dimensions survive mappa_carica by construction, yet setting them
         * HERE means a map loaded before the first WM_SIZE is already round
         * rather than becoming round on the first resize. */
        winq_mappa_aggiorna_proporzioni(h);

        if (mappa_carica(winq_mappa, percorso, err, sizeof(err), &riga)) {
            winq_mappa_accesa = true;
            info_report("winq: key map loaded from %s", percorso);
        } else {
            winq_mappa_accesa = false;
            error_report("winq: map %s line %d: %s", percorso, riga, err);
        }
        g_free(percorso);
        return 0;
    }

    case WINQ_MSG_MAPPA_SPEGNI: {
        MappaAzione az[MAPPA_AZIONI_MAX];
        int n;

        winq_mappa_impara_chiudi();
        if (winq_mappa) {
            n = mappa_rilascia_tutto(winq_mappa, az, MAPPA_AZIONI_MAX);
            winq_mappa_accoda_azioni(h, az, n);
        }
        winq_mappa_accesa = false;
        return 0;
    }

    case WINQ_MSG_MAPPA_IMPARA:
        /* lParam is the same ownership transfer as above;
         * winq_mappa_gestisci_impara frees it on every branch. h is passed for
         * the same reason as WINQ_MSG_MAPPA_CARICA/SPEGNI above:
         * winq_mappa_accoda_azioni needs it to release fingers before turning
         * the map off. */
        winq_mappa_gestisci_impara(h, (char *)lp);
        return 0;
    }
    return DefWindowProc(h, msg, wp, lp);
}


/* CONVERTING A CLIENT-AREA SIZE INTO A WINDOW SIZE, in one place.
 *
 * Two callers: window creation and resolution change. Previously they were two
 * separate calculations, and DPI awareness made them diverge -- one per-DPI
 * and the other using system DPI frozen at startup -- reopening at LAUNCH the
 * same trap closed on rotation. A single helper cannot diverge.
 *
 * Requires winq.hwnd to already exist, because DPI is queried from the WINDOW:
 * the only way to get the scale of the monitor it actually sits on rather than
 * the primary one. */
static void winq_dimensiona_cliente(int w, int h)
{
    /* Inside the container the shell decides the area, not the guest scanout. */
    if (winq_session.parent) { return; }
    RECT r = { 0, 0, w, h };
    DWORD stile = (DWORD)GetWindowLongPtrA(winq.hwnd, GWL_STYLE);
    /* Read even though today it is always 0 (CreateWindowEx(0, ...) below):
     * border calculation must still account for it, or it would silently lie
     * the day a WS_EX_* appears. */
    DWORD stile_ex = (DWORD)GetWindowLongPtrA(winq.hwnd, GWL_EXSTYLE);

    if (winq_fn_adjust && winq_fn_dpi) {
        UINT dpi = winq_fn_dpi(winq.hwnd);

        /* Zero is what GetDpiForWindow returns for an invalid handle: fall
         * back to baseline instead of propagating it, or border math would
         * produce nonsense. Same guard and reason as dpi_di_finestra in
         * app/shell/dpi.c. */
        if (!dpi) {
            dpi = 96;
        }
        winq_fn_adjust(&r, stile, FALSE, stile_ex, dpi);
    } else {
        /* Without per-DPI functions the process is not aware anyway, so system
         * DPI is the only scale in play and this is the right path: same math
         * as before this work. AdjustWindowRectEx rather than
         * AdjustWindowRect: the per-DPI branch above uses stile_ex, and the
         * two branches must not diverge -- see comment above this function. */
        AdjustWindowRectEx(&r, stile, FALSE, stile_ex);
    }
    /* A portrait framebuffer can be taller than the desktop, especially with
     * guest_scale enabled. Fit only the host client, keeping guest resolution
     * and aspect intact, so navigation never ends up below the work area. */
    MONITORINFO monitor = { .cbSize = sizeof(MONITORINFO) };
    RECT current;
    if (GetMonitorInfo(MonitorFromWindow(winq.hwnd, MONITOR_DEFAULTTONEAREST),
                       &monitor) && GetWindowRect(winq.hwnd, &current)) {
        int border_w = r.right-r.left-w, border_h = r.bottom-r.top-h;
        int available_w = monitor.rcWork.right-monitor.rcWork.left-border_w;
        int available_h = monitor.rcWork.bottom-monitor.rcWork.top-border_h;
        if (available_w > 0 && available_h > 0 && w > 0 && h > 0) {
            double scale_w = (double)available_w/w;
            double scale_h = (double)available_h/h;
            double scale = MIN(1.0, MIN(scale_w, scale_h));
            int outer_w = MAX(1, (int)(w*scale)) + border_w;
            int outer_h = MAX(1, (int)(h*scale)) + border_h;
            int x = MAX(monitor.rcWork.left,
                        MIN(current.left, monitor.rcWork.right-outer_w));
            int y = MAX(monitor.rcWork.top,
                        MIN(current.top, monitor.rcWork.bottom-outer_h));
            SetWindowPos(winq.hwnd, NULL, x, y, outer_w, outer_h, SWP_NOZORDER);
            return;
        }
    }
    SetWindowPos(winq.hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top,
                 SWP_NOMOVE | SWP_NOZORDER);
}

bool winq_create_window(int w, int h)
{
    if (!winq_session_parent()) {
        error_report("winq/session: invalid parent, owner, session or DPI context");
        return false;
    }
    WNDCLASSEX wc = {
        .cbSize = sizeof(wc),
        .lpfnWndProc = winq_wndproc,
        .hInstance = GetModuleHandle(NULL),
        .hCursor = LoadCursor(NULL, IDC_ARROW),
        .lpszClassName = "winq",
        /* CS_OWNDC is mandatory for the WGL path and harmless for EGL. Without
         * it, each GetDC can return a DIFFERENT HDC for the same window, and
         * the pixel format set on one does not apply to another:
         * wglCreateContext would fail on an HDC apparently identical to one
         * that worked. With CS_OWNDC the window has a single HDC for life. */
        .style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC,
    };
    if (!RegisterClassEx(&wc)) {
        error_report("winq: RegisterClassEx failed, error %lu", GetLastError());
        return false;
    }

    /* w and h passed as-is, not through AdjustWindowRect: no HWND exists yet
     * to query DPI from, so any border math would use the same startup-frozen
     * system DPI the rest of this file deliberately avoids -- not a better
     * estimate, just the same trap one step earlier. Create with this size
     * (acting as a placeholder) and fix IMMEDIATELY afterward with
     * winq_dimensiona_cliente, once the handle exists and real DPI can be
     * queried from the window. The window is not visible yet (ShowWindow comes
     * later), so this intermediate step is unseen. */
    RECT area = {0, 0, w, h};
    if (winq_session.parent) { GetClientRect(winq_session.parent, &area); }
    winq.hwnd = CreateWindowEx(winq_session.parent ? WS_EX_NOPARENTNOTIFY : 0,
                               "winq", "Android",
                               winq_session.parent ? WS_CHILD | WS_CLIPSIBLINGS : WS_OVERLAPPEDWINDOW,
                               winq_session.parent ? 0 : CW_USEDEFAULT,
                               winq_session.parent ? 0 : CW_USEDEFAULT,
                               area.right, area.bottom,
                               winq_session.parent, NULL, wc.hInstance, NULL);
    if (!winq.hwnd) {
        error_report("winq: CreateWindowEx failed, error %lu", GetLastError());
        return false;
    }
    winq_dimensiona_cliente(w, h);
    if (!winq_session_start()) { DestroyWindow(winq.hwnd); return false; }
    const char *power_test = getenv("WINQ_HOST_POWER_TEST");
    winq_power_test = power_test && !strcmp(power_test, "1");
    if (winq_power_test) {
        DWORD (WINAPI *register_callback)(DWORD, HANDLE, PHPOWERNOTIFY) = NULL;
        winq_power_library = LoadLibraryExW(L"PowrProf.dll", NULL,
                                          LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (winq_power_library) {
            register_callback = (void *)GetProcAddress(winq_power_library,
                                "PowerRegisterSuspendResumeNotification");
            winq_power_unregister = (void *)GetProcAddress(winq_power_library,
                                "PowerUnregisterSuspendResumeNotification");
        }
        if (register_callback && winq_power_unregister) {
            winq_power_subscribe.callback = winq_power_callback;
            DWORD result = register_callback(2 /* DEVICE_NOTIFY_CALLBACK */,
                             &winq_power_subscribe, &winq_power_callback_notification);
            if (result != ERROR_SUCCESS) {
                winq_power_callback_notification = NULL;
                error_report("winq/power: callback registration failed: %lu", result);
            } else {
                info_report("winq/power: direct suspend/resume callback registered");
            }
        }
        if (!winq_power_callback_notification) {
            winq_power_notification = RegisterSuspendResumeNotification(
                winq.hwnd, DEVICE_NOTIFY_WINDOW_HANDLE);
            if (!winq_power_notification) {
                error_report("winq/power: window notification registration failed: %lu", GetLastError());
            } else {
                info_report("winq/power: window suspend/resume fallback registered");
            }
        }
        winq_display_notification = RegisterPowerSettingNotification(
            winq.hwnd, &winq_console_display_guid, DEVICE_NOTIFY_WINDOW_HANDLE);
        if (!winq_display_notification) {
            error_report("winq/power: display diagnostic registration failed: %lu", GetLastError());
        } else {
            info_report("winq/power: console display diagnostic registered; does not pause the VM");
        }
    }
    {
        RECT cliente;

        /* winq.geom ALWAYS comes from GetClientRect or WM_SIZE, never a
         * hardcoded number: if SetWindowPos inside winq_dimensiona_cliente
         * did not get the requested size, writing w/h here would overwrite the
         * real value (from the already-processed WM_SIZE) with the desired one. */
        GetClientRect(winq.hwnd, &cliente);
        /* ONLY POINT WHERE THE WINDOW THREAD WRITES winq.geom, without
         * violating the single-writer rule: here the main loop is BLOCKED in
         * qemu_sem_wait inside winq_avvia_thread, resuming only after the
         * qemu_sem_post following this write -- the semaphore is also the
         * barrier making it visible there. From here on only the drain writes
         * winq.geom. */
        winq.geom.win_w = cliente.right;
        winq.geom.win_h = cliente.bottom;
    }
    ShowWindow(winq.hwnd, SW_SHOW);
    return true;
}

/* THE WINDOW THREAD.
 *
 * A Win32 window belongs to the thread that CREATED it: its wndproc always
 * runs there, as does the modal loop Windows enters inside DefWindowProc when
 * the user grabs a border or title bar. Creating the window here is therefore
 * all it takes to keep that modal loop from stalling QEMU's main loop and VM.
 *
 * THE SEMAPHORE IS NOT CAUTION: winq_present_init must create the GL context
 * on the HWND, so winq_init cannot proceed until the window exists. It also
 * carries FAILURE as well as success, or a failed CreateWindowEx would leave
 * the main loop waiting forever -- worse than the bug it reports. */
static QemuThread winq_thread;
static QemuSemaphore winq_pronta;
static bool winq_finestra_creata;
static int winq_iniziale_w, winq_iniziale_h;

/* WINQ_TRACCIA_AVVIO=1: breadcrumbs on the window thread.
 *
 * WHY IT EXISTS. With a locally built opengl32.dll (Mesa 26.2.0-rc3,
 * research/mesa-src) QEMU exits silently with code 87 right after winq_init.
 * Everything else is already ruled out, each with a test: not virglrenderer
 * (exits 87 even with virtio-gpu-pci), not Venus, not DLL shape (monolithic
 * like the shipped one), not even the DLL itself -- with -display none QEMU
 * runs. And the heartbeat never starts: the breadcrumbs in winq-loop.c print
 * nothing. That leaves this thread, the only other thing of ours alive then.
 *
 * Twin of winq_traccia_avvio() in winq-loop.c: duplicated rather than
 * exported because it is an active-diagnosis tool, not an API, and a new
 * header for two lines costs more than it pays. */
static void winq_traccia_finestra(const char *dove)
{
    static int acceso = -1;

    if (acceso < 0) {
        const char *v = getenv("WINQ_TRACCIA_AVVIO");

        acceso = (v && *v == '1') ? 1 : 0;
    }
    if (acceso) {
        info_report("winq-window-trace: %s", dove);
    }
}

static void *winq_thread_corpo(void *opaque)
{
    MSG m;
    BOOL r;

    winq_traccia_finestra("thread started");
    winq_finestra_creata = winq_create_window(winq_iniziale_w, winq_iniziale_h);
    winq_traccia_finestra(winq_finestra_creata ? "window created"
                                               : "window NOT created");
    qemu_sem_post(&winq_pronta);
    if (!winq_finestra_creata) {
        return NULL;
    }

    /* GetMessage rather than PeekMessage, the difference making this thread
     * nearly free: it sleeps until a message arrives instead of busy-polling
     * every five ms as the pump inside the heartbeat did. */
    winq_traccia_finestra("entering the message loop");
    while ((r = winq_session_message(&m)) != 0) {
        if (r == -1) {
            error_report("winq: GetMessage failed (%lu), the window "
                     "thread exits", GetLastError());
            break;
        }
        TranslateMessage(&m);
        DispatchMessage(&m);
    }

    winq_session_close();
    if (winq_power_notification) {
        UnregisterSuspendResumeNotification(winq_power_notification);
        winq_power_notification = NULL;
    }
    if (winq_display_notification) {
        UnregisterPowerSettingNotification(winq_display_notification);
        winq_display_notification = NULL;
    }
    if (winq_power_callback_notification) {
        DWORD result = winq_power_unregister(winq_power_callback_notification);
        if (result == ERROR_SUCCESS) {
            winq_power_callback_notification = NULL;
        } else {
            error_report("winq/power: callback unregister failed: %lu; module kept loaded", result);
        }
    }
    if (winq_power_library && !winq_power_callback_notification) {
        FreeLibrary(winq_power_library);
        winq_power_library = NULL;
    }

    /* r == 0 is WM_QUIT, i.e. a REQUESTED close; r == -1 is a GetMessage
     * error. Distinguishing them is the point of the diagnostic: opposite
     * causes that look identical from outside -- QEMU silently vanishing. */
    winq_traccia_finestra(r == 0
                          ? "message loop ended: WM_QUIT, close requested"
                          : "message loop ended: GetMessage failed");

    /* REACHED ONLY ON FAILURE, and must be loud. A live virtual machine with
     * no window is the worst failure: invisible QEMU, killable only from Task
     * Manager. Same reasoning as winq_scadenza_scattata in winq-loop.c.
     *
     * Do not call qmp_quit from here: it wants the BQL, and this file's rule
     * is to call nothing in QEMU. Enqueue it, and the main loop exits. */
    {
        WinqRec fine;

        memset(&fine, 0, sizeof(fine));
        fine.tipo = WINQ_REC_CHIUSURA;
        fine.guscio_ha_risposto = false;
        fine.inatteso = true;
        winq_accoda(&fine);
    }
    return NULL;
}

bool winq_avvia_thread(int w, int h)
{
    winq_iniziale_w = w;
    winq_iniziale_h = h;
    /* Queue before thread: wndproc may already enqueue inside CreateWindowEx,
     * which delivers WM_CREATE and WM_SIZE synchronously before returning the
     * handle. */
    winq_coda_init();
    qemu_sem_init(&winq_pronta, 0);
    /* DETACHED: nobody will ever join this thread. On close the process exits,
     * and waiting for it would add latency to the exit path -- measured at
     * 4485 ms, already tight against Windows shutdown. */
    qemu_thread_create(&winq_thread, "winq-finestra", winq_thread_corpo, NULL,
                       QEMU_THREAD_DETACHED);
    qemu_sem_wait(&winq_pronta);
    return winq_finestra_creata;
}
