/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-loop.c -- the MAIN-LOOP side of the -display winq backend.
 *
 * The split between this file and winq-window.c is the boundary between the
 * two threads, encoded in FILES rather than a comment because a comment cannot
 * be violated by accident:
 *
 *     winq-window.c   the window thread. Win32, wndproc, translating messages
 *                     into records. Calls nothing in QEMU.
 *     winq-loop.c     this file. QEMU: DisplayChangeListener, queue draining,
 *                     heartbeat, paced presentation, shell command pipe,
 *                     refresh-rate announcement, resolution. ALWAYS runs on
 *                     the main loop, so it may hold the BQL and call dpy_*.
 *
 * WHY THE SPLIT. A Windows modal loop stalled the virtual machine -- 23,848 ms
 * MEASURED on 04/08/2026 while holding the border, versus zero stalls at rest
 * -- because the message pump lived inside a main-loop timer. See
 * docs/superpowers/specs/2026-08-04-finestra-thread-proprio-design.md.
 *
 * THIS COMMIT CHANGES NOTHING, IT ONLY MOVES: the thread lands in the next
 * commit. Separating them lets you read the split diff without burying it
 * under nine hundred lines that only changed files.
 */
#include "qemu/osdep.h"
#include "qemu/main-loop.h"   /* qemu_bh_new, for wakeup from the thread */
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-control.h"
#include "qemu/error-report.h"
#include "system/system.h"
#include "system/runstate.h"
#include "hw/core/cpu.h"
#include "system/whpx.h"
#include "ui/console.h"
#include "winq.h"
#include "winq-queue.h"
#include "winq-idle.h"

/* All this state belongs to the main loop, never to the wndproc. */
static QEMUTimer *winq_battito;
static int winq_periodo_ms;
static bool winq_adattivo;
static bool winq_a_riposo;
static bool winq_riposo_diag;
static int64_t winq_ultima_attivita_ms;

void winq_segnala_attivita(void)
{
    winq_ultima_attivita_ms = qemu_clock_get_ms(QEMU_CLOCK_REALTIME);
    if (winq_battito && winq_a_riposo) {
        winq_a_riposo = false;
        timer_mod(winq_battito, winq_ultima_attivita_ms + winq_periodo_ms);
    }
}

/* THE THREE TOUCH NUMBERS MUST MATCH.
 *
 * winq-queue.h copies InputMultiTouchType values instead of including QEMU,
 * because including it would destroy that module's ability to be tested
 * standalone without the QEMU tree. The risk that someone renumbers that enum
 * unnoticed is closed here: if they diverge, compilation stops. A touch
 * translated with the wrong number would send BEGIN instead of END, leaving a
 * finger down forever. */
QEMU_BUILD_BUG_ON(WINQ_TOCCO_BEGIN  != INPUT_MULTI_TOUCH_TYPE_BEGIN);
QEMU_BUILD_BUG_ON(WINQ_TOCCO_UPDATE != INPUT_MULTI_TOUCH_TYPE_UPDATE);
QEMU_BUILD_BUG_ON(WINQ_TOCCO_END    != INPUT_MULTI_TOUCH_TYPE_END);

static QEMUTimer *winq_scadenza;

static void winq_scadenza_scattata(void *opaque)
{
    /* THE SHELL DID NOT ANSWER. It may have died between the signal and
     * shutdown, or adb may have failed to reach the guest. Either way, staying
     * alive without a window is the worst failure, so exit as before --
     * announcing it, because a silent forced exit would be indistinguishable
     * from yesterday's. */
    error_report("winq: the shell did not shut Android down within 30 s: exiting "
                 "anyway. The data partition may not have been closed "
                 "cleanly.");
    qmp_quit(NULL);
}

void winq_arma_scadenza_chiusura(void)
{
    if (winq_scadenza) {
        return;
    }
    winq_scadenza = timer_new_ms(QEMU_CLOCK_REALTIME, winq_scadenza_scattata,
                                 NULL);
    timer_mod(winq_scadenza, qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + 30000);
}
/* THE SHELL COMMAND PIPE.
 *
 * A single text command, newline-terminated:
 *     risoluzione <width> <height>
 *
 * WHY READ FROM THE PUMP AND NOT A THREAD: the guest texture lives in the
 * main thread's GL context, and dpy_set_ui_info must be called from there.
 * Sharing the context across threads is the first risk the host-window spec
 * forbids.
 *
 * WHY PeekNamedPipe BEFORE ReadFile: a blocking read would stop the pump
 * whenever nobody writes -- i.e. almost always -- freezing the Android window.
 * That is also why the command is newline-delimited text: a fixed-length
 * format would require reassembling partial reads, which is the code people
 * get wrong in non-blocking reads. */
static HANDLE winq_tubo = INVALID_HANDLE_VALUE;

/* Off unless the isolated profile explicitly opts in. Main-loop/BQL only. */
static bool winq_host_pause_owned;
static bool winq_host_power_enabled(void)
{
    const char *enabled = getenv("WINQ_HOST_POWER_TEST");
    return enabled && !strcmp(enabled, "1");
}

static void winq_host_power(bool suspend)
{
    CPUState *cpu;
    if (!winq_host_power_enabled()) {
        return;
    }
    if (suspend) {
        if (winq_host_pause_owned) {
            return;
        }
        if (!runstate_is_running()) {
            info_report("winq/power: host suspend while VM already stopped; state preserved");
            return;
        }
        if (vm_stop(RUN_STATE_PAUSED)) {
            error_report("winq/power: cannot pause VM before host suspend");
            return;
        }
        winq_host_pause_owned = true;
        bool frozen = whpx_enabled() && whpx_host_suspend_time();
        info_report("winq/power: VM paused before host suspend; partition time %s",
                    frozen ? "suspended" : "not suspended (API unavailable or failed)");
        return;
    }
    if (winq_host_pause_owned) {
        winq_host_pause_owned = false;
        if (runstate_check(RUN_STATE_PAUSED)) {
            vm_start();
            info_report("winq/power: host resume restarted the VM paused by this handler");
        } else {
            info_report("winq/power: host resume preserves changed VM run state");
        }
    } else {
        info_report("winq/power: host resume without an owned pause; run state preserved");
    }
    if (runstate_is_running()) {
        CPU_FOREACH(cpu) {
            qemu_cpu_kick(cpu);
        }
    }
}

static void winq_tubo_apri(void)
{
    winq_tubo = CreateNamedPipeA("\\\\.\\pipe\\HabumiShell.commands",
                                 PIPE_ACCESS_INBOUND,
                                 PIPE_TYPE_BYTE | PIPE_READMODE_BYTE |
                                 PIPE_NOWAIT,
                                 1, 0, 4096, 0, NULL);
    if (winq_tubo == INVALID_HANDLE_VALUE) {
        info_report("winq: no command pipe (%lu): rotation from the "
                    "shell will not work", GetLastError());
    }
}

static void winq_tubo_esegui(const char *comando)
{
    int w = 0, h = 0, rotazione = 0;

    /* Diagnostic replay pauses only this VM, never changes host power state. */
    if (winq_host_power_enabled() && !strcmp(comando, "host-power suspend")) {
        winq_host_power(true);
        return;
    }
    if (winq_host_power_enabled() && !strcmp(comando, "host-power resume")) {
        winq_host_power(false);
        return;
    }

    /* "mappa carica <path>" and "mappa impara <...>": the rest of the line,
     * comando+13, is passed verbatim -- winq_tubo_passo (above) already
     * stripped both the terminating \n (never copied into accumulo) and every
     * \r, just as it already does for "risoluzione" below, so nothing needs
     * stripping twice.
     *
     * g_strdup here, g_free in wndproc (winq-window.c): ownership of the
     * string transfers with the posted message and must be honored even if
     * wndproc rejects it -- see the comment on WINQ_MSG_MAPPA_CARICA in
     * winq.h. POST, NEVER SEND, for the same reason as WINQ_MSG_DIMENSIONA: a
     * SendMessage from this thread (the main loop) to the window thread
     * reopens the exact deadlock the two-thread split was built to close. */
    if (!strncmp(comando, "mappa carica ", 13)) {
        PostMessageA(winq.hwnd, WINQ_MSG_MAPPA_CARICA, 0,
                     (LPARAM)g_strdup(comando + 13));
        return;
    }
    if (!strncmp(comando, "mappa impara ", 13)) {
        PostMessageA(winq.hwnd, WINQ_MSG_MAPPA_IMPARA, 0,
                     (LPARAM)g_strdup(comando + 13));
        return;
    }
    if (!strcmp(comando, "mappa spegni")) {
        PostMessageA(winq.hwnd, WINQ_MSG_MAPPA_SPEGNI, 0, 0);
        return;
    }

    if (sscanf(comando, "risoluzione %d %d %d", &w, &h, &rotazione) >= 2) {
        /* Validate instead of forwarding anything to the device: with width or
         * height ZERO, virtio-gpu DISABLES the output
         * (hw/display/virtio-gpu-base.c:116-120), turning the screen off so
         * the command looks like it did nothing. */
        if (w < 320 || h < 320 || w > 8192 || h > 8192) {
            info_report("winq: resolution %dx%d refused, outside 320..8192",
                        w, h);
            return;
        }
        if (rotazione < 0 || rotazione > 3) { return; }
        winq.geom.rotation = rotazione;
        winq_imposta_risoluzione(w, h);
        return;
    }
    info_report("winq: unrecognised command on the pipe: %s", comando);
}

/* Closes the server-side connection to this client and immediately re-arms
 * the single instance to listen for the next one. THIS CALL WAS MISSING, the
 * critical bug found in review: shell/pipe.c opens, writes, and closes a
 * client handle on every command (a choice justified there), but when the
 * client closes, the SERVER instance stays CONNECTED to a gone client until
 * someone calls DisconnectNamedPipe. With nMaxInstances = 1, the next shell
 * CreateFileA finds all instances busy and fails with ERROR_PIPE_BUSY (231):
 * from the second press of "rotate" onward the pipe is dead. Calling
 * ConnectNamedPipe alone (as this function previously did on every pump tick)
 * is NOT enough: without DisconnectNamedPipe first, the instance stays stuck
 * on the vanished client and ConnectNamedPipe does not release it.
 *
 * The bug stayed INVISIBLE because the adb fallback (settings put system
 * user_rotation) rotates the screen on its own anyway: rotation worked, the
 * pipe was dead, and nobody noticed without checking the shell panel or QEMU's
 * log. */
static void winq_tubo_riarma(void)
{
    DisconnectNamedPipe(winq_tubo);
    ConnectNamedPipe(winq_tubo, NULL);   /* non-blocking with PIPE_NOWAIT */
}

static void winq_tubo_passo(void)
{
    static char accumulo[512];
    static int quanti;
    DWORD disponibili = 0;
    char pezzo[256];
    DWORD letti;
    DWORD i;

    if (winq_tubo == INVALID_HANDLE_VALUE) {
        return;
    }
    ConnectNamedPipe(winq_tubo, NULL);   /* non-blocking with PIPE_NOWAIT */
    if (!PeekNamedPipe(winq_tubo, NULL, 0, NULL, &disponibili, NULL)) {
        /* ERROR_BROKEN_PIPE: the client closed with nothing left to read.
         * Without re-arming here too, the instance stays stuck just like the
         * normal case handled below, blocking the next command. */
        if (GetLastError() == ERROR_BROKEN_PIPE) {
            winq_tubo_riarma();
        }
        return;
    }
    if (!disponibili) {
        return;
    }
    winq_segnala_attivita();
    if (!ReadFile(winq_tubo, pezzo, sizeof(pezzo), &letti, NULL) || !letti) {
        if (GetLastError() == ERROR_BROKEN_PIPE) {
            winq_tubo_riarma();
        }
        return;
    }
    for (i = 0; i < letti; i++) {
        if (pezzo[i] == '\n' || quanti >= (int)sizeof(accumulo) - 1) {
            accumulo[quanti] = '\0';
            if (quanti) {
                winq_tubo_esegui(accumulo);
            }
            quanti = 0;
            /* Command complete: shell/pipe.c opens, writes, and closes on
             * every command, so by now the client is gone or closing.
             * Disconnect and re-arm IMMEDIATELY, before the next pump tick can
             * accept a new client: see the comment on winq_tubo_riarma for why
             * DisconnectNamedPipe is needed. */
            winq_tubo_riarma();
        } else if (pezzo[i] != '\r') {
            accumulo[quanti++] = pezzo[i];
        }
    }
}
/* DRAINING: the only place window records become QEMU calls.
 *
 * ALWAYS runs on the main loop -- whether called from the bottom half below,
 * from the heartbeat, or from .dpy_refresh -- so the BQL is already held and
 * nothing extra is acquired.
 *
 * Touch slot state lives here and never crosses the boundary: this function
 * calls winq_slot_per_pointer with the ID verbatim as it arrived from Windows. */
static void winq_coda_drena(void)
{
    static unsigned long scartati_detti;
    unsigned long scartati;
    WinqRec r;

    while (winq_coda_prendi(&r)) {
        winq_segnala_attivita();
        switch (r.tipo) {
        case WINQ_REC_PUNTATORE:
            /* pos_valida false: coordinates are ignored by
             * winq_handle_pointer_event, which reuses the slot's last known
             * position -- the failed GetPointerInfo and
             * WM_(POINTER)CAPTURECHANGED branch, where a release needs no
             * position. Pass zero instead of whatever sits in the record, so
             * if someone inspects these numbers in a log they read as "absent"
             * rather than a plausible value. */
            winq_handle_pointer_event(
                winq_slot_per_pointer(r.id, (InputMultiTouchType)r.tocco),
                r.pos_valida ? r.x : 0, r.pos_valida ? r.y : 0,
                (InputMultiTouchType)r.tocco);
            break;
        case WINQ_REC_TASTO:
            winq_key((WPARAM)r.vk, (LPARAM)r.info, r.premuto);
            break;
        case WINQ_REC_ROTELLA:
            winq_rotella(r.delta);
            break;
        case WINQ_REC_DIMENSIONE:
            winq.geom.win_w = r.w;
            winq.geom.win_h = r.h;
#ifdef CONFIG_OPENGL
            /* Starts a NEW swap-chain convergence: without this the retry
             * limit runs out once per process instead of once per resize. */
            winq_present_nuova_dimensione();
#endif
            break;
        case WINQ_REC_ESPONI:
            winq.expose = true;
            break;
        case WINQ_REC_HOST_SUSPEND:
            winq_host_power(true);
            if (r.power_ack) {
                HANDLE ack = (HANDLE)(uintptr_t)r.power_ack;
                SetEvent(ack);
                CloseHandle(ack);
            }
            break;
        case WINQ_REC_HOST_RESUME:
            winq_host_power(false);
            break;
        case WINQ_REC_CHIUSURA:
            if (r.inatteso) {
                error_report("winq: the window message loop has "
                             "ended by itself: exiting, because a virtual "
                             "machine alive without a window can only be closed "
                             "from Task Manager");
                qmp_quit(NULL);
            } else if (r.guscio_ha_risposto) {
                winq_arma_scadenza_chiusura();
            } else {
                qmp_quit(NULL);
            }
            break;
        default:
            /* Do not stay silent: an unknown type means producer and consumer
             * disagree, a build bug disguised as data. */
            warn_report_once("winq: unknown record type %d in the queue",
                             (int)r.tipo);
            break;
        }
    }

    /* Report drops when the count CHANGES, not every tick: every tick would be
     * hundreds of identical lines per second. */
    scartati = winq_coda_scartati();
    if (scartati != scartati_detti) {
        warn_report("winq: %lu window events dropped in total, the "
                    "queue filled up", scartati);
        scartati_detti = scartati;
    }
}

/* Wakeup from the window thread.
 *
 * WHY A BOTTOM HALF INSTEAD OF WAITING FOR THE HEARTBEAT: the heartbeat runs
 * every five milliseconds, and an event waiting up to five milliseconds is
 * delayed for nothing. qemu_bh_schedule is how any thread in QEMU asks the
 * main loop to run something ASAP (include/qemu/aio.h): copy the precedent,
 * do not invent one. */
static QEMUBH *winq_bh;

static void winq_bh_corpo(void *opaque)
{
    winq_coda_drena();
}

void winq_sveglia(void)
{
    /* May arrive before winq_init created the bottom half: wndproc already
     * enqueues inside CreateWindowEx. The record is not lost -- it stays in
     * the queue and the first drain picks it up. */
    if (winq_bh) {
        qemu_bh_schedule(winq_bh);
    }
}

/* .dpy_refresh. The Win32 queue is drained FIRST, the one place we diverge
 * from sdl2_gl_refresh (ui/sdl2-gl.c:112-124), which drains it last.
 *
 * The obvious reasoning -- "draining it last avoids one frame of delay" -- is
 * the opposite of true, worth recording because it was written wrong once.
 * WM_SIZE and WM_PAINT set winq.expose, consumed by winq_present_frame: if the
 * queue drains AFTER presentation, a flag set now is only seen next turn, one
 * GUI_REFRESH_INTERVAL_DEFAULT (~30 ms) later.
 *
 * For SDL the reverse order adds no delay, not because of ordering:
 * SDL_WINDOWEVENT_RESIZED/EXPOSED call sdl2_redraw() IMMEDIATELY inside
 * sdl2_poll_events (ui/sdl2.c:603-614), with no deferred flag. Copying SDL's
 * order without its mechanism left the 30 ms delay in place.
 *
 * Draining first also helps touch, which is why the reordering happened in the
 * touch task: queued WM_POINTERUPDATE events are translated and pushed into
 * virtio BEFORE graphic_hw_update asks the guest for the new frame, so the
 * frame produced in this turn can already reflect the finger. With the old
 * order the finger was always read one frame behind the image showing it.
 *
 * No measured downside (see Task 5 report): the order introduces no recursion,
 * because winq_pump_messages calls neither graphic_hw_update nor
 * winq_present_frame -- WM_SIZE and WM_PAINT only set a flag. */
/* THE FAST INPUT HEARTBEAT.
 *
 * WHY IT EXISTS. QEMU calls .dpy_refresh from its generic timer, every
 * GUI_REFRESH_INTERVAL_DEFAULT = 30 ms (ui/console.c:47, 874-883). Thirty ms
 * is fine for redrawing a screen and too slow for input: the Surface digitizer
 * produces at 120 Hz or more, so you sample one event in four.
 *
 * Worse than sampling is BATCHING. Draining the Win32 queue once every 30 ms
 * translates and delivers every accumulated WM_POINTERUPDATE to virtio at the
 * exact same instant. MEASURED with getevent inside the guest on consecutive
 * SYN_REPORTs of a real finger:
 *
 *     +35.3  +38.4  +28.4  +22.4  +27.8 ms     <-- the refresh cycle
 *     +0.1   +0.0   +0.0   +0.0   +0.0  ms     <-- bursts at the same instant
 *
 * Android computes finger velocity from sample timestamps: with zero spacing
 * velocity is undefined, and without velocity there is no inertia.
 *
 * WHY A TIMER AND NOT A THREAD. The guest texture lives in the main thread's
 * GL context, and presenting from another thread would mean sharing it -- the
 * first risk the spec forbids. timer_new_ms(QEMU_CLOCK_REALTIME, ...) runs on
 * the main loop, the same mechanism QEMU uses for gui_update in
 * gui_setup_refresh (ui/console.c:108-124): copy precedent, do not invent.
 *
 * WHY THE HEARTBEAT STILL PRESENTS, THROUGH A THROTTLE. A frame produced by
 * the guest must appear within the heartbeat period (5 ms) instead of QEMU's
 * 30 ms refresh, or resizing converges too slowly. Yet calling
 * winq_present_frame() on every heartbeat tick is NOT as harmless as it first
 * looked: up to 200 presentations/s to a compositor showing at most 120, on
 * the same main thread serving virtio -- MEASURED to cost real latency on
 * virtio transit, not just the guard check winq_present_frame does when
 * nothing is new. The fix is winq_presenta_a_cadenza (below), which caps
 * presentation to panel cadence without slowing this heartbeat: see the
 * comment above that function for the full measurement.
 *
 * The period is tunable via WINQ_PERIODO_MS so its effect can be MEASURED
 * instead of guessed. Clamped to 1..30 ms; default 5 sits below the 120 Hz
 * digitizer period (8.3 ms) without dropping where timer overhead itself
 * dominates.
 *
 * When idle, the heartbeat drops to 30 ms after 250 ms without activity. The
 * bottom half still delivers records immediately and restores the active
 * cadence. GL/2D frames also wake it. The pipe remains polled: the first
 * command after an idle pause can wait up to 30 ms, then wakes the heartbeat
 * too. An explicit WINQ_PERIODO_MS disables adaptation. */
static int winq_leggi_periodo(void)
{
    const char *v = getenv("WINQ_PERIODO_MS");
    int ms;

    if (!v || !*v) {
        return 5;
    }
    ms = atoi(v);
    if (ms < 1) {
        ms = 1;
    } else if (ms > 30) {
        /* Above 30 ms makes no sense: that is QEMU's refresh period, which
         * pumps anyway. */
        ms = 30;
    }
    return ms;
}

/* THE PRESENTATION THROTTLE, and why it is not the heartbeat timer.
 *
 * THE MEASURED PROBLEM. Until this work winq_tick called winq_present_frame()
 * on every tick, i.e. up to 200 presentations/s to a compositor showing at
 * most 120 (hz=120 shipped, guest at 2560x1600), on the same main thread
 * serving virtio. Diagnosis: guest app work 0.18 ms/frame
 * (input+animation+layout+draw+upload combined), GPU 7 ms, yet "issue draw
 * commands" waited 9.22 ms on virtio transit and 5.60 ms for a free buffer,
 * with guest CPU under load 449% idle out of 600% (119% sys vs 26% user). The
 * guest is neither CPU- nor GPU-bound: it pays a fixed virtio transit latency
 * per frame, and every ms spent presenting is a ms the guest is not served.
 *
 * THE MEASUREMENT, taken by INTERLEAVING arms (5, 8, 16, 5, 8, 16) instead of
 * running them back to back. Interleaving is not pedantry: an earlier
 * sequential series was invalidated by machine drift -- four consecutive runs
 * of the SAME config yielded 6.19% and 23.15% janky frames, worsening by
 * LAUNCH order rather than by the variable. Alternating spreads drift evenly
 * across all arms.
 *
 *   interval          round 1   round 2
 *   5 ms (previous)    11.78%    19.93%
 *   8 ms (from hz=120) 10.37%     6.23%     <- lowest in BOTH
 *   16 ms              12.98%    17.88%
 *
 * HOW MUCH IT PROVES, honestly. The direction is consistent -- 8 ms wins two
 * out of two, along with median frame time (17 and 13 ms vs 19-21) -- the
 * MAGNITUDE is not: in round 1 the three arms sit within 2.6 points, i.e.
 * indistinguishable, while in round 2 they spread from 6% to 20%. With three
 * arms, winning twice in a row has about an 11% chance of being luck. A clue
 * that holds up, not a proof.
 *
 * WHAT THIS MEASUREMENT REFUTED, worth more than what it confirmed: an earlier
 * single pair reported 5 ms -> 16 ms as 34.40% -> 14.61%, and that number had
 * been written here. False: 16 ms is worse than 8 in both rounds and does not
 * beat 5. It was noise. If anyone re-measures and finds differently, trust the
 * interleaved series rather than a single pair.
 *
 * What stands independently of the numbers is the reasoning: 200
 * presentations/s to a compositor showing 120, on the thread serving virtio,
 * is wasted work regardless of how much removing it saves. And the best value
 * turns out to be what the code derives from the announced hz, which is why it
 * derives it instead of hardcoding it.
 *
 * NOT the right fix: WINQ_PERIODO_MS governs one timer doing two jobs, and its
 * 5 ms period was chosen for the 120 Hz digitizer (see comment above
 * winq_leggi_periodo) -- slowing it would worsen the 2015 delayed input events
 * over 1691 frames already measured. Two independent cadences are needed:
 * input pumped on every heartbeat as today, presentation capped to panel
 * cadence.
 *
 * WHY IT SKIPS NOTHING. winq_present_frame() returns immediately if nothing is
 * new (winq_updates, winq.expose): this throttle does not choose WHAT to
 * present, only WHEN to try. An unconsumed update stays pending and is picked
 * up on the first eligible attempt, at most winq_presenta_intervallo_ms later
 * -- no later, because winq_tick keeps trying every winq_periodo_ms (5 ms
 * default), much faster than the interval being enforced. An expose or resize
 * therefore stays pending at most one interval, never more.
 *
 * TWO CALLERS, ONE GATE. winq_present_frame() was called by both winq_tick and
 * winq_display_refresh: leaving either un-gated would defeat it. Both now call
 * only winq_presenta_a_cadenza(), never winq_present_frame() directly (no
 * other caller in this file). */
static int64_t winq_presenta_ultima_ms = -1;   /* -1: nothing presented yet */
static int winq_presenta_intervallo_ms = 16;   /* fallback until hz is known */
static int winq_presenta_ms_forzato;           /* from WINQ_PRESENTA_MS, 0 = unforced */

/* WINQ_PRESENTA_MS, in the spirit of WINQ_PERIODO_MS and WINQ_HZ: forces the
 * minimum interval between two presentations so 8 ms vs 16 ms can be compared
 * WITHOUT rebuilding, instead of guessing. Read once in winq_init, like
 * winq_leggi_periodo: the value must not change mid-measurement. Clamped to
 * 1..100 ms: below 1 ms is no longer a throttle, above 100 ms (10 Hz) measures
 * nothing realistic for a compositor. */
static int winq_presenta_leggi_forzato_ms(void)
{
    const char *v = getenv("WINQ_PRESENTA_MS");
    int ms;

    if (!v || !*v) {
        return 0;
    }
    ms = atoi(v);
    if (ms < 1) {
        ms = 1;
    } else if (ms > 100) {
        ms = 100;
    }
    return ms;
}

/* Converts guest-announced hz to minimum interval between two presentations.
 * hz <= 1 covers both -1 (GetDC failed on the window) and 0/1 (panel declares
 * no usable rate, see winq_hz_da_annunciare): in both cases compositor cadence
 * is unknown, and 16 ms (60 Hz) is the safe fallback. Otherwise 1000/hz:
 * 120 Hz -> 8 ms, 60 Hz -> 16 ms, matching the table above.
 *
 * THE 1 ms FLOOR IS NOT PARANOIA. WINQ_HZ is parsed with atoi() with no cap
 * (see winq_hz_da_annunciare), so a one-digit typo -- WINQ_HZ=1200 instead of
 * 120 -- would yield 1000/1200 = 0 by integer truncation. An interval of zero
 * silently DISABLES the throttle: presentation reverts to every heartbeat, the
 * behavior this code exists to remove, with no log line saying so. Same floor
 * winq_presenta_leggi_forzato_ms enforces, for the same reason. */
static int winq_presenta_da_hz(int hz)
{
    int ms;

    if (hz <= 1) {
        return 16;
    }
    ms = 1000 / hz;
    return ms > 0 ? ms : 1;
}

/* Recomputes winq_presenta_intervallo_ms ONLY when it makes sense: when the
 * refresh rate announced to the guest changes, not on every tick. Called from
 * the only two places already invoking winq_hz_da_annunciare()
 * (winq_annuncia_frequenza on scanout change, winq_imposta_risoluzione on
 * rotation), passing the hz they already obtained: this function NEVER calls
 * GetDC/GetDeviceCaps itself, which would be 200 calls/s from the heartbeat
 * instead of the few times the rate can actually change. Not a third source of
 * truth for refresh rate: winq_hz_da_annunciare stays the single decision;
 * this function only turns it into an interval.
 *
 * WINQ_PRESENTA_MS, if set, always wins: an active measurement must not be
 * disturbed by automatic recomputation. */
static void winq_presenta_ricalcola_intervallo(int hz)
{
    static uint32_t hz_visto;
    static bool hz_visto_mai;
    int nuovo;

    if (winq_presenta_ms_forzato) {
        return;
    }
    if (hz_visto_mai && hz_visto == (uint32_t)hz) {
        return;   /* same hz as before, interval unchanged */
    }
    hz_visto_mai = true;
    hz_visto = (uint32_t)hz;

    nuovo = winq_presenta_da_hz(hz);
    if (nuovo != winq_presenta_intervallo_ms) {
        winq_presenta_intervallo_ms = nuovo;
        info_report("winq: minimum interval between two presentations %d ms "
                    "(hz=%d)", nuovo, hz);
    }
}

/* THE SINGLE GATE: called by winq_tick and winq_display_refresh instead of
 * winq_present_frame() directly, so neither presents more often than
 * winq_presenta_intervallo_ms. Does not drop an update: simply avoids retrying
 * before the interval elapses, and winq_present_frame() itself returns
 * immediately if nothing is new (see comment above this block). */
static void winq_presenta_a_cadenza(void)
{
    int64_t adesso = qemu_clock_get_ms(QEMU_CLOCK_REALTIME);

    if (winq_presenta_ultima_ms >= 0 &&
        adesso - winq_presenta_ultima_ms < winq_presenta_intervallo_ms) {
        return;
    }
    winq_presenta_ultima_ms = adesso;
#ifdef CONFIG_OPENGL
    winq_present_frame();
#endif
}

/* WINQ_TRACCIA_AVVIO=1: breadcrumbs on the first heartbeat iterations.
 *
 * WHY IT EXISTS. With a locally built opengl32.dll (Mesa 26.2.0-rc3 from
 * research/mesa-src) QEMU exits with code 87 right AFTER winq_init without
 * printing anything -- even with virtio-gpu-pci, i.e. without virgl. The last
 * log line is the last line of winq_init, so we cannot even tell whether the
 * heartbeat fires once. These lines say so.
 *
 * ONLY THE FIRST ITERATIONS (cap 16 in code below; originally four). At 200
 * ticks/s one info_report per tick would flood the log and distort what is
 * measured -- measured today: an error_report on a slow pipe costs 356 us,
 * more than an entire tick. Same reason other diagnostics summarize per second
 * instead of printing per event. */
static void winq_traccia_avvio(const char *dove)
{
    static int acceso = -1;
    static int giri;

    if (acceso < 0) {
        const char *v = getenv("WINQ_TRACCIA_AVVIO");

        acceso = (v && *v == '1') ? 1 : 0;
    }
    if (!acceso || giri >= 16) {
        return;
    }
    giri++;
    info_report("winq-trace: %s", dove);
}

static void winq_tick(void *opaque)
{
    int64_t ora;
    int periodo;
    static int64_t diag_inizio;
    static unsigned diag_rapidi, diag_lenti;

    /* Draining also runs here in addition to the bottom half: safety net if a
     * wakeup were lost, costing one comparison when the queue is empty.
     *
     * The shell pipe, by contrast, can ONLY live here. It used to live inside
     * the message pump, not for its own reason: the pump was simply the only
     * thing running often. It never needed the window, and it could not run on
     * the window thread -- its command ends up in dpy_set_ui_info, which wants
     * the BQL. */
    winq_traccia_avvio("tick: entered");
    winq_coda_drena();
    winq_traccia_avvio("tick: queue drained");
    winq_tubo_passo();
    winq_traccia_avvio("tick: command pipe processed");
    winq_presenta_a_cadenza();
    winq_traccia_avvio("tick: presented");
    ora = qemu_clock_get_ms(QEMU_CLOCK_REALTIME);
    periodo = winq_risparmio_periodo(ora, winq_ultima_attivita_ms,
                                    winq_periodo_ms, winq_adattivo);
    winq_a_riposo = periodo > winq_periodo_ms;
    if (winq_riposo_diag) {
        if (winq_a_riposo) {
            diag_lenti++;
        } else {
            diag_rapidi++;
        }
        if (!diag_inizio) {
            diag_inizio = ora;
        } else if (ora - diag_inizio >= 1000) {
            info_report("winq-idle: window=%" PRId64 " ms active=%u idle=%u",
                        ora - diag_inizio, diag_rapidi, diag_lenti);
            diag_inizio = ora;
            diag_rapidi = diag_lenti = 0;
        }
    }
    timer_mod(winq_battito, ora + periodo);
}
/* TELLING THE GUEST WHAT REFRESH RATE THE HOST PANEL RUNS AT.
 *
 * THE BUG, reported by the user as "the refresh rate feels a bit so-so, not
 * quite butter-smooth, though totally usable". It was not speed: measured draw
 * times are 5 ms median with 0.69% janky frames, i.e. great. It was CADENCE.
 *
 * MEASURED:
 *     host panel       60 Hz
 *     guest display    74.99 Hz
 *
 * The guest produces 75 frames/s on a panel showing 60: fifteen per second are
 * dropped, unevenly -- four shown, one dropped, repeat. A visible stutter
 * every ~80 ms that no drawing optimization touches, because frames are drawn
 * well and then thrown away.
 *
 * WHERE 75 COMES FROM. QEMU, hw/display/edid-generate.c:390:
 *     uint32_t refresh_rate = info->refresh_rate ? info->refresh_rate : 75000;
 * i.e. 75 Hz when nobody says otherwise. That field arrives from the display
 * backend via dpy_set_ui_info -> virtio_gpu_base_ui_info
 * (hw/display/virtio-gpu-base.c:110), and no QEMU backend sets it: ui/sdl2.c
 * calls dpy_set_ui_info on resize passing only width and height, leaving
 * refresh_rate at zero. That is why -display sdl also measures 74.99 Hz.
 *
 * At 60 vs 60 the ratio is an exact 1:1: every guest frame matches one panel
 * scanout. On a 120 Hz panel the guest will run at 120, because the value is
 * READ rather than hardcoded -- a constant 60 would be right on this machine
 * and wrong on the next.
 *
 * PASS THE CURRENT RESOLUTION, NOT THE WINDOW'S, deliberately. QemuUIInfo
 * carries geometry and refresh rate together, and passing the window size
 * would RESIZE the guest -- what sdl does, a separate behavior change (no
 * black bars, but also Android relayout and touch remapping). Here we change
 * one thing only.
 *
 * RE-SEND ON EVERY RESOLUTION CHANGE, not just once. The first attempt hooked
 * the first frame with a known resolution, which was 640x480: the boot
 * framebuffer, before Android sets the real mode. The guest got told "you are
 * 640x480 at 60 Hz": the rate came out right and RESOLUTION collapsed --
 * measured with "wm size" -> "Physical size: 640x480".
 *
 * The fix is not guessing the right moment (the same gamble with a different
 * number): remember what we said and correct it as soon as it becomes false.
 * There is no feedback loop because we pass the guest's CURRENT resolution: an
 * instruction asking to change nothing, carrying the rate along. */
/* SINGLE DECISION for what refresh rate to announce to the guest: WINQ_HZ if
 * set, otherwise what the panel reports via GetDeviceCaps(VREFRESH).
 *
 * TWO CALLERS, the reason this function exists: winq_annuncia_frequenza (on
 * scanout change) and winq_imposta_risoluzione (on rotation). Previously each
 * decided on its own, and winq_imposta_risoluzione always re-read
 * GetDeviceCaps ignoring WINQ_HZ. With hz=120 as shell default the symptom was
 * silent: boot at 120, press "rotate", and the rate reverted to the panel's
 * without a single log line -- smoothness changed after rotation and never
 * came back, and the symptom did not name the cause. Same class of fix already
 * made for border calculation; see winq_dimensiona_cliente.
 *
 * WINQ_HZ forces the value, to MEASURE rather than guess.
 *
 * Why it exists: this panel has variable refresh. It reports 24, 30, 48, 60,
 * 75, 100, and 120 Hz with MaxRefreshRate 120, and Windows switches it via
 * Dynamic Refresh Rate. GetDeviceCaps(VREFRESH) therefore returns a SNAPSHOT
 * of a changing value, and picking a "right" one is a decision, not a read.
 *
 * The 60 obtained in practice is defensible for a specific reason: it divides
 * both 60 and 120 evenly, so it stays stutter-free in BOTH DRR states -- at
 * 120 each guest frame lasts two scans, at 60 one. Asking for 120 gives
 * smoother motion when the panel is at 120 and wasted work when it drops to
 * 60. Which wins is a measurement, not an opinion, and this env var is how to
 * take it:
 *     WINQ_HZ=120 -> qemu/scripts/misura-prestazioni.sh
 * Comparison is in qemu/PRESTAZIONI.md.
 *
 * Returns -1 if GetDC on the window failed (cause: window, not panel), 0 or 1
 * if GetDeviceCaps(VREFRESH) answered that (cause: panel reports no usable
 * rate). Two distinct faults with two distinct causes, and the caller
 * (winq_annuncia_frequenza) tells them apart: previously failed GetDC returned
 * 0 and got conflated with a real VREFRESH of 0, blaming the panel for a
 * problem that was not its fault. */
static int winq_hz_da_annunciare(void)
{
    const char *forzato = getenv("WINQ_HZ");
    HDC dc;
    int hz;

    if (forzato && *forzato) {
        return atoi(forzato);
    }
    dc = GetDC(winq.hwnd);
    if (!dc) {
        return -1;
    }
    hz = GetDeviceCaps(dc, VREFRESH);
    ReleaseDC(winq.hwnd, dc);
    return hz;
}

static void winq_annuncia_frequenza(void)
{
    static uint32_t detto_w, detto_h, detto_hz;
    QemuUIInfo info;
    int hz;

    /* ONLY FROM THE SCANOUT PATH. The first attempt announced on the first
     * known resolution of any kind, which was the boot framebuffer: the guest
     * was told "you are 640x480 at 60 Hz", rate came out right and resolution
     * collapsed SELF-CONSISTENTLY -- once down at 640x480 nothing changed any
     * more, so re-sending on changes could not catch it either. */
    if (!winq_present_in_scanout() ||
        winq.geom.guest_w <= 0 || winq.geom.guest_h <= 0) {
        return;
    }
    if (detto_w == (uint32_t)winq.geom.guest_w &&
        detto_h == (uint32_t)winq.geom.guest_h && detto_hz) {
        return;   /* already announced, and still true */
    }

    hz = winq_hz_da_annunciare();

    /* Same hz, reused for the minimum presentation interval: see
     * winq_presenta_ricalcola_intervallo for why winq_hz_da_annunciare() is
     * not called a second time. */
    winq_presenta_ricalcola_intervallo(hz);

    /* -1 is failed GetDC on the window: window's fault, not the panel's, and
     * likely transient (a valid HWND rarely fails GetDC). Do not cache it:
     * retry on the next scanout instead of staying stuck on QEMU's default for
     * the rest of the session as the branch below used to do. */
    if (hz == -1) {
        info_report("winq: GetDC on the window failed, cannot "
                    "read the panel refresh rate: keeping the default of "
                    "QEMU at 75 Hz, it will be retried at the next scanout");
        return;
    }

    /* GetDeviceCaps returns 0 or 1 for "hardware default", values we must not
     * forward to the guest: a 1 Hz EDID is worse than 75 Hz. Leave it to
     * QEMU's default in that case. */
    if (hz <= 1) {
        info_report("winq: the panel declares no refresh rate (VREFRESH=%d), "
                    "keeping QEMU's default of 75 Hz", hz);
        detto_w = winq.geom.guest_w;
        detto_h = winq.geom.guest_h;
        detto_hz = 1;   /* non-zero, so we do not retry on every frame */
        return;
    }

    memset(&info, 0, sizeof(info));
    info.width = winq.geom.guest_w;
    info.height = winq.geom.guest_h;
    info.refresh_rate = (uint32_t)hz * 1000;   /* QEMU expects milliHz */

    /* delay = false: not a resize burst, a single announcement. */
    if (dpy_set_ui_info(winq.dcl.con, &info, false) == 0) {
        info_report("winq: announced the panel refresh rate to the guest, %d Hz "
                    "(%dx%d). Without it QEMU would declare 75, and on a panel at "
                    "%d Hz the extra frames would be dropped in jerks.",
                    hz, info.width, info.height, hz);
    } else {
        info_report("winq: the device does not accept QemuUIInfo, the rate stays "
                    "QEMU's own (75 Hz)");
    }
    detto_w = info.width;
    detto_h = info.height;
    detto_hz = info.refresh_rate;
}

/* Changes guest resolution and fits the window.
 *
 * Reuses the same dpy_set_ui_info used to announce refresh rate: QemuUIInfo
 * carries geometry AND refresh rate together, so the rate must be passed again
 * or it reverts to QEMU's default 75 Hz (hw/display/edid-generate.c:390) and
 * brings back 75-on-60 judder. */
void winq_imposta_risoluzione(int w, int h)
{
    QemuUIInfo info;
    /* Same decision as winq_annuncia_frequenza, via winq_hz_da_annunciare:
     * previously this function re-read GetDeviceCaps on its own ignoring
     * WINQ_HZ, so rotation silently reverted the guest to the panel rate even
     * with hz forced at launch. See comment above winq_hz_da_annunciare for
     * the measured symptom and panel reason. */
    int hz = winq_hz_da_annunciare();

    /* Same hz, reused for the minimum presentation interval: see
     * winq_presenta_ricalcola_intervallo for why winq_hz_da_annunciare() is
     * not called a second time. */
    winq_presenta_ricalcola_intervallo(hz);

    memset(&info, 0, sizeof(info));
    info.width = (uint32_t)w;
    info.height = (uint32_t)h;
    /* hz<=1 (unknown, or panel declares no rate: see winq_hz_da_annunciare and
     * the twin check in winq_annuncia_frequenza) must not be forwarded to the
     * guest: pass 0, which QemuUIInfo reads as "unspecified", deferring to
     * QEMU's default. */
    info.refresh_rate = (hz > 1) ? (uint32_t)hz * 1000 : 0;

    if (dpy_set_ui_info(winq.dcl.con, &info, false) != 0) {
        info_report("winq: the device does not accept QemuUIInfo, resolution "
                    "unchanged");
        return;
    }
    info_report("winq: guest resolution -> %dx%d at %d Hz", w, h, hz);

    /* The window follows: a portrait resolution in a landscape window would
     * create huge black bars, almost worse than not rotating. Keep position
     * and change only size, via winq_dimensiona_cliente (above
     * winq_create_window).
     *
     * WHY THAT HELPER AND NOT AdjustWindowRect HERE -- the first of two DPI
     * awareness traps. AdjustWindowRect computes border thickness from the
     * SYSTEM DPI captured at PROCESS STARTUP: in a per-monitor-v2 process that
     * number is frozen while the real border follows the monitor the window
     * sits on. winq_dimensiona_cliente queries the window's own DPI
     * (winq_fn_dpi), the real DPI of the monitor it actually sits on.
     *
     * SYMPTOM IF AdjustWindowRect WERE USED: after rotation the client area
     * would NOT match the resolution requested from the guest, reintroducing
     * black bars or cropping. Only visible AFTER pressing "rotate", not at
     * launch -- the hardest way to blame this change. */
    /* POST, DO NOT SEND. SetWindowPos delivers WM_SIZE SYNCHRONOUSLY to the
     * window-owning thread: calling it from here would block the main loop
     * whenever the user holds the border, recreating the 23,848 ms stall on a
     * path -- rotation -- nobody would suspect. See the comment on
     * WINQ_MSG_DIMENSIONA in winq.h. */
    PostMessageA(winq.hwnd, WINQ_MSG_DIMENSIONA, (WPARAM)w, (LPARAM)h);
}

static void winq_display_refresh(DisplayChangeListener *dcl)
{
    /* THE PUMP GOES FIRST, AND TOUCH REQUIRES IT. MEASURED.
     *
     * Draining the Win32 queue at the start means this turn's WM_POINTER*
     * events are translated and pushed to virtio BEFORE graphic_hw_update asks
     * the guest for a frame: the guest sees the input and draws its reaction
     * in the same turn.
     *
     * With the pump LAST -- sdl2_gl_refresh's order, which I restored by
     * mistake -- NOTHING reaches the guest: a two-minute getevent capture
     * showed zero BTN_TOUCH and zero positions, versus 37 presses and 37
     * releases measured with the right order. Not a one-turn delay: touch
     * stops passing altogether.
     *
     * Introduces no recursion: winq_pump_messages calls neither
     * graphic_hw_update nor winq_present_frame -- WM_SIZE and WM_PAINT only
     * set a flag consumed by winq_present_frame below.
     *
     * The price, measured and accepted: a flag raised now is seen next turn,
     * i.e. ~30 ms delay on resize. Invisible, and preferable to touch never
     * arriving.
     */
    /* WHO EATS THE MAIN LOOP, behind WINQ_SND_DIAG.
     *
     * QEMU's audio timer and this function run on the SAME thread. With
     * Spotify active the timer drops from 285 to 89-119 ticks/s and audio
     * crackles as the host buffer runs dry. The question is how much of that
     * time drawing takes: measure the three parts separately to tell whether
     * throttling presentation helps or whether cost sits in the guest
     * producing frames (graphic_hw_update), where presentation plays no role.
     */
    if (getenv("WINQ_SND_DIAG")) {
        static int64_t winq_inizio;
        static unsigned long winq_giri, winq_drena, winq_disegno, winq_presenta;
        int64_t t0 = g_get_monotonic_time();
        int64_t t1, t2, t3;

        winq_coda_drena();
        t1 = g_get_monotonic_time();
        winq_annuncia_frequenza();
        graphic_hw_update(dcl->con);
        t2 = g_get_monotonic_time();
        winq_presenta_a_cadenza();
        t3 = g_get_monotonic_time();

        winq_giri++;
        winq_drena += (unsigned long)(t1 - t0);
        winq_disegno += (unsigned long)(t2 - t1);
        winq_presenta += (unsigned long)(t3 - t2);
        if (!winq_inizio) {
            winq_inizio = t0;
        } else if (t0 - winq_inizio >= 1000000) {
            error_report("winq-screen/s: ticks=%lu drain=%lu us draw=%lu us "
                         "present=%lu us (total %lu ms per second)",
                         winq_giri, winq_drena / winq_giri,
                         winq_disegno / winq_giri, winq_presenta / winq_giri,
                         (winq_drena + winq_disegno + winq_presenta) / 1000);
            winq_inizio = t0;
            winq_giri = winq_drena = winq_disegno = winq_presenta = 0;
        }
        return;
    }

    winq_coda_drena();
    winq_annuncia_frequenza();
    graphic_hw_update(dcl->con);
    winq_presenta_a_cadenza();
}

/* Single ops table with GL callbacks always present: winq has no 2D fallback
 * table like ui/sdl2.c (dcl_2d_ops), because without GL it has no way to draw
 * at all -- EGL brings pixels to the window. That is why winq_early_init
 * rejects gl=off instead of registering crippled ops. Field names and
 * signatures come from qemu/API-QEMU.md section 2. */
const DisplayChangeListenerOps winq_dcl_ops = {
    .dpy_name             = "winq",
    .dpy_refresh          = winq_display_refresh,
#ifdef CONFIG_OPENGL
    .dpy_gfx_switch       = winq_present_gfx_switch,
    .dpy_gfx_update       = winq_present_gfx_update,
    .dpy_gfx_check_format = console_gl_check_format,

    .dpy_gl_scanout_texture = winq_present_scanout_texture,
    .dpy_gl_scanout_disable = winq_present_scanout_disable,
    .dpy_gl_update          = winq_present_gl_update,
#endif
};

/* Why .early_init is needed, measured unexpectedly: "-device virtio-gpu-gl-pci"
 * (used regardless of -display backend, to stay comparable with sdl) refuses
 * to realize if global display_opengl is not set, and QEMU exits with "The
 * display backend does not have OpenGL support enabled" -- before reaching
 * winq_init. hw/display/virtio-gpu-gl.c:127 reads the flag and does not care
 * which backend raised it. Hook and pattern copied from ui/sdl2.c:845-853
 * (sdl2_display_early_init).
 *
 * We do NOT raise the flag by hand here: egl_init inside
 * winq_present_early_init does it (ui/egl-helpers.c:733), after truly
 * initializing EGL. The difference is not style: raising the flag without a
 * real GL context is exactly what Task 3 measured, causing "assertion failed:
 * (con->gl)" at ui/console.c:985 a few lines into guest boot because
 * virglrenderer immediately asks for a context via dpy_gl_ctx_create
 * (hw/display/virtio-gpu-virgl.c:1315-1327). The flag and the four
 * DisplayGLCtxOps go together or not at all.
 *
 * EGL initialization lives here instead of winq_init because virglrenderer
 * inspects qemu_egl_display when deciding which callbacks to start with
 * (hw/display/virtio-gpu-virgl.c:1445-1458), and .early_init is the only
 * point guaranteed before device realize. */
static void winq_early_init(DisplayOptions *o)
{
    DisplayGLMode mode = DISPLAY_GL_MODE_ON;

    /* BEFORE ANYTHING ELSE, not merely "soon": DPI awareness is not
     * retroactive for an already-created window, and .early_init is the first
     * point guaranteed before device realize -- well before
     * winq_create_window inside winq_init. */
    winq_dpi_dichiara();

    if (o->has_gl) {
        mode = o->gl;
    }

    if (mode == DISPLAY_GL_MODE_OFF) {
        /* Report the cause and exit instead of opening a silent black window:
         * this version of winq presents only via EGL, so without GL it has no
         * drawing path -- not even a degraded one. */
        error_report("winq: needs \"-display winq,gl=on\": without GL this "
                     "backend has no way to draw on the window. "
                     "Alternatively use -display sdl.");
        exit(1);
    }

#ifdef CONFIG_OPENGL
    if (!winq_present_early_init(mode)) {
        exit(1);   /* cause already reported, along with the remedy */
    }
#else
    error_report("winq: this QEMU was built without OpenGL. "
                 "Use -display sdl.");
    exit(1);
#endif
}

static void winq_init(DisplayState *ds, DisplayOptions *o)
{
    QemuConsole *con = NULL;
    int i;

    /* The graphic console, not just any first console: with -serial and
     * -monitor in play, index 0 is not guaranteed to be virtio-gpu's. Same
     * scan as ui/egl-headless.c:223-229. */
    for (i = 0;; i++) {
        QemuConsole *c = qemu_console_lookup_by_index(i);
        if (!c) {
            break;
        }
        if (qemu_console_is_graphic(c)) {
            con = c;
            break;
        }
    }
    if (!con) {
        error_report("winq: no graphics console to show. "
                     "Is a display device missing from the command line?");
        exit(1);
    }

    /* Initial dimensions are provisional: the guest's first dpy_gfx_switch or
     * dpy_gl_scanout_texture will correct them. 1280x800 is what virtio-gpu
     * announces today with this command line. */
    if (!winq_avvia_thread(1280, 800)) {
        error_report("winq: cannot create the window. Fall back to -display sdl.");
        exit(1);
    }

    /* Bottom half right after: from here on the window thread can wake the
     * main loop instead of making records wait for the heartbeat. Before this
     * line records are not lost anyway -- the first drain finds them queued. */
    winq_bh = qemu_bh_new(winq_bh_corpo, NULL);

    /* Before any message: the pump runs only inside winq_display_refresh,
     * which starts with register_displaychangelistener below, yet the window
     * already exists and a finger placed now would enqueue WM_POINTERDOWN. For
     * struct touch_slot zero is not idle; see winq_input_init. */
    winq_input_init();

    winq.con = con;
    winq.dcl.con = con;    /* without this dpy_gl_scanout_texture would never
                            * reach us: ui/console.c:1037 delivers only to
                            * listeners with dcl->con == con */
    winq.dcl.ops = &winq_dcl_ops;

#ifdef CONFIG_OPENGL
    /* Mandatory order: context ops on the console first, then presentation
     * surface, then listener registration. qemu_console_set_display_gl_ctx
     * must precede register_displaychangelistener because the latter calls
     * console_compatible_with (ui/console.c:570-598), which for a
     * GRAPHIC_FLAGS_GL device demands the console already have a context or
     * fails with &error_fatal. */
    winq.dgc.ops = &winq_gl_ctx_ops;
    qemu_console_set_display_gl_ctx(con, &winq.dgc);

    if (!winq_present_init()) {
        exit(1);   /* cause and remedy already reported by winq_present_init */
    }
#endif

    register_displaychangelistener(&winq.dcl);

    /* Shell command pipe: rotation requests arrive from there. Opened here
     * rather than earlier because receiving commands makes no sense before the
     * console exists. */
    winq_tubo_apri();

    /* Fast input heartbeat, armed last: before this line neither console nor
     * context exists, and presenting would make no sense. */
    winq_periodo_ms = winq_leggi_periodo();
    /* A forced cadence stays fixed to preserve old A/B tests.
     * WINQ_IDLE_ADAPTIVE=0 allows comparing with all other knobs equal. */
    {
        const char *forzato = getenv("WINQ_PERIODO_MS");
        const char *adattivo = getenv("WINQ_IDLE_ADAPTIVE");

        winq_adattivo = !(forzato && *forzato) &&
                        !(adattivo && !strcmp(adattivo, "0"));
        winq_riposo_diag = getenv("WINQ_IDLE_DIAG") != NULL;
    }
    winq_segnala_attivita();
    winq_battito = timer_new_ms(QEMU_CLOCK_REALTIME, winq_tick, NULL);
    timer_mod(winq_battito, qemu_clock_get_ms(QEMU_CLOCK_REALTIME));
    info_report("winq: input heartbeat every %d ms "
                "(WINQ_PERIODO_MS to change it)", winq_periodo_ms);
    if (winq_adattivo) {
        info_report("winq: idle safety heartbeat 30 ms after 250 ms without "
                    "input, commands or frames; input wakeups remain immediate");
    } else {
        info_report("winq: idle safety heartbeat fixed at %d ms", winq_periodo_ms);
    }

    /* Read once, like winq_periodo_ms above: see comment on
     * winq_presenta_leggi_forzato_ms for why. If unforced,
     * winq_presenta_intervallo_ms stays at the 16 ms fallback until the first
     * scanout reveals the real hz via winq_presenta_ricalcola_intervallo. */
    winq_presenta_ms_forzato = winq_presenta_leggi_forzato_ms();
    if (winq_presenta_ms_forzato) {
        winq_presenta_intervallo_ms = winq_presenta_ms_forzato;
        info_report("winq: minimum interval between two presentations forced to "
                    "%d ms (WINQ_PRESENTA_MS)", winq_presenta_intervallo_ms);
    } else {
        info_report("winq: minimum interval between two presentations %d ms "
                    "(fallback, hz not announced yet)",
                    winq_presenta_intervallo_ms);
    }
}

static QemuDisplay qemu_display_winq = {
    .type       = DISPLAY_TYPE_WINQ,
    .early_init = winq_early_init,
    .init       = winq_init,
};

static void register_winq(void)
{
    qemu_display_register(&qemu_display_winq);
}

type_init(register_winq);
