/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq.h -- state shared across the modules of the -display winq backend.
 *
 * Includes both <windows.h> and QEMU headers: a combination with known
 * conflicts (windows.h defines macros such as "interface", "ERROR", and
 * "min"/"max" that collide with symbols used elsewhere in QEMU sources).
 * The tree's convention to avoid that, seen in include/qemu/thread-win32.h and
 * include/system/whpx-internal.h, is not "never include windows.h in a
 * header": it is that qemu/osdep.h -- which EVERY QEMU .c file includes first
 * (tree-wide rule, not ours) -- already includes <windows.h> on _WIN32 (via
 * include/system/os-win32.h) after defining WIN32_LEAN_AND_MEAN. When this
 * header is reached -- always after osdep.h, never before, because
 * winq-window.c includes osdep.h on its first line -- <windows.h> has already
 * been included: the #include below is a no-op blocked by its own include
 * guard (_WINDOWS_), and no windows.h macro collides with an earlier QEMU
 * header because none precedes it. ui/win32-kbd-hook.c enjoys the same
 * guarantee and does not include windows.h on its own, using "void *hwnd"
 * instead of HWND in its header (include/ui/win32-kbd-hook.h) so it does not
 * commit to include order where unnecessary. Here HWND is needed in the shared
 * state, so it is included, ALWAYS after osdep.h in the consuming .c file.
 */
#ifndef WINQ_H
#define WINQ_H
#include <windows.h>
#include "ui/console.h"
#include "winq-coord.h"

typedef struct WinqState {
    HWND hwnd;
    WinqGeom geom;         /* updated on every WM_SIZE and guest switch */
    DisplayChangeListener dcl;
    DisplayGLCtx dgc;      /* the four DisplayGLCtxOps: see winq-present.c */
    QemuConsole *con;
    /* The window received WM_SIZE or WM_PAINT: the current contents must be
     * redrawn even if the guest sent no updates. Same role as
     * SDL_WINDOWEVENT_EXPOSED -> sdl2_redraw() in ui/sdl2.c. Without it,
     * resizing the window while the guest is idle leaves the old image
     * stretched and looks like a presentation bug. */
    bool expose;
} WinqState;

extern WinqState winq;                    /* single window in v1 */

/* winq's DisplayChangeListener operations. Not static because winq-present.c
 * needs to compare against it in dpy_gl_ctx_is_compatible_dcl, just as
 * ui/sdl2.c:832-835 compares against &dcl_gl_ops. */
extern const DisplayChangeListenerOps winq_dcl_ops;

/* Spawns the window thread and waits until the window exists. Returns false if
 * creation failed, with the reason already reported. Caller is winq_init, on
 * the main loop, and it cannot proceed earlier: winq_present_init needs the
 * HWND. */
bool winq_avvia_thread(int w, int h);

/* Asks the main loop to drain the queue as soon as it can. Called from the
 * window thread, and it is the ONLY QEMU function that thread touches:
 * qemu_bh_schedule is designed to be called from any thread and does not take
 * the BQL (include/qemu/aio.h). */
void winq_sveglia(void);

/* On the main loop: input, commands, and frames re-enable the fast tick. */
void winq_segnala_attivita(void);

/* Message by which the main loop asks the window to resize. wParam = width,
 * lParam = height of the CLIENT area.
 *
 * EXISTS FOR A SPECIFIC REASON, and removing it would reopen the bug this work
 * closes. SetWindowPos delivers WM_SIZE SYNCHRONOUSLY to the window's owning
 * thread: calling it from the main loop while that thread is in a modal loop
 * would block waiting on it, stopping the virtual machine -- through the back
 * door, on the rotation path, where nobody would suspect it.
 *
 * GENERAL RULE: from the main loop to the window, POST, never SEND. That
 * applies to SetWindowPos, SendMessage, and any API that delivers a message
 * synchronously. READS are unaffected -- GetClientRect, GetDpiForWindow, and
 * GetDC do not go through the owning thread's queue and do not block. */
#define WINQ_MSG_DIMENSIONA (WM_APP + 1)

/* Key-map commands, posted from the main loop to the window thread. POST,
 * NEVER SEND: a SendMessage from here would recreate the exact deadlock the
 * window thread was built to close. See WINQ_MSG_DIMENSIONA above for the full
 * reason.
 *
 * WINQ_MSG_MAPPA_CARICA and WINQ_MSG_MAPPA_IMPARA carry in LPARAM a string
 * allocated with g_strdup by the poster (winq-loop.c) and freed with g_free by
 * the receiver (winq-window.c). This is an OWNERSHIP transfer and must be
 * honored on error paths too: forgetting it leaks memory on every command that
 * takes that path. WINQ_MSG_MAPPA_SPEGNI carries no string; lParam is 0. */
#define WINQ_MSG_MAPPA_CARICA  (WM_APP + 2)
#define WINQ_MSG_MAPPA_SPEGNI  (WM_APP + 3)
#define WINQ_MSG_MAPPA_IMPARA  (WM_APP + 4)

/* Changes guest resolution and fits the window. Called from the shell command
 * pipe. */
void winq_imposta_risoluzione(int w, int h);

/* Creates the top-level window, initial client area w x h. Returns false if
 * RegisterClassEx or CreateWindowEx fails (error already reported with
 * error_report). */
bool winq_create_window(int w, int h);

/* --- the two functions that cross the boundary between the two files ----
 *
 * These are the ONLY ones: winq-window.c and winq-loop.c communicate through
 * them, through the queue (winq-queue.h), and through the winq struct above.
 * Nothing else. If this list grows, the boundary is fraying -- that is the
 * signal to watch.
 *
 * There were three until the thread split: winq_dimensiona_cliente went back
 * to static because the main loop no longer calls it directly. It posts
 * WINQ_MSG_DIMENSIONA and lets the window-owning thread run it, for the
 * reason written on that macro. */

/* winq-window.c. Declares DPI awareness, and must be called BEFORE any window
 * exists: the declaration is not retroactive for an already-created window.
 * Caller is winq_early_init, in winq-loop.c. */
void winq_dpi_dichiara(void);

/* winq-loop.c. Arms the 30 s deadline by which the shell must have shut down
 * Android after close was signaled to it. It is a QEMU timer, so it lives on
 * the main-loop side; caller is the drain loop when it receives the close
 * record. */
void winq_arma_scadenza_chiusura(void);

/* --- winq-input.c: touch ------------------------------------------------
 *
 * Not under CONFIG_OPENGL: touch has nothing to do with presentation, and
 * keeping it always compiled ensures a build without GL fails where the actual
 * problem is (winq_early_init, which says to use -display sdl) instead of
 * randomly on input symbols. */

/* Resets the slots to idle. MANDATORY before the first event: for
 * struct touch_slot, zero is NOT idle; see the comment on the function in
 * winq-input.c. Called from winq_init. */
void winq_input_init(void);

/* Single entry point per pointer event. (wx, wy) are window CLIENT
 * coordinates: the conversion from screen coordinates is done by the caller,
 * because it holds the message's HWND. */
void winq_handle_pointer_event(uint64_t slot, int wx, int wy,
                               InputMultiTouchType type);

/* Maps Windows' non-contiguous pointer ID to a contiguous slot index. Returns
 * INPUT_EVENT_SLOTS_MAX when no slot is available: the caller may still pass
 * it to winq_handle_pointer_event, which drops it. */
uint64_t winq_slot_per_pointer(UINT32 pointer_id, InputMultiTouchType type);

/* True if WINQ_DIAG_TOCCO is enabled in the environment. Exported so the
 * pointer-type filter in winq-window.c can also report what it dropped: a
 * silently rejected pointer is indistinguishable from one that never arrived. */
bool winq_diag_tocco(void);

/* Keyboard. Single entry point, called by winq-window.c for
 * WM_(SYS)KEYDOWN/UP with the message's wp/lp: vk is the virtual-key code
 * (wParam), NOT used for translation (it depends on the host keyboard layout);
 * info is lParam, from which the positional scan code (bits 16-23) and the
 * extended-key bit (bit 24) are extracted. See the comment on the function in
 * winq-input.c. */
void winq_key(WPARAM vk, LPARAM info, bool premuto);

/* Wheel. delta is from WM_MOUSEWHEEL, signed and not necessarily a multiple
 * of 120: accumulation lives inside. */
void winq_rotella(int delta);

#ifdef CONFIG_OPENGL
/* --- winq-present.c: GL context and guest texture presentation ----------
 *
 * All under CONFIG_OPENGL because egl-helpers.c/egl-context.c/shader.c and
 * console-gl.c, which winq-present.c reuses, are built into the binary only
 * when OpenGL was found (ui/meson.build: opengl_ss). Without GL, winq has no
 * drawing path and refuses to start rather than opening a silent black window:
 * see winq_early_init. */

/* Initializes EGL (ANGLE) and sets display_opengl. Must be called from
 * .early_init, before device realize, because virtio-gpu-gl reads
 * display_opengl there and virglrenderer checks qemu_egl_display when deciding
 * which callbacks to start with (hw/display/virtio-gpu-virgl.c:1445-1458).
 * Returns false with the reason already reported. */
bool winq_present_early_init(DisplayGLMode mode);

/* Creates the presentation context and EGL surface on winq.hwnd.
 * Must be called after winq_create_window. Returns false with the reason
 * reported. */
bool winq_present_init(void);

/* The four context operations (include/ui/console.h:279-295), assigned to
 * winq.dgc.ops. They are what makes con->gl non-NULL and thus avoids
 * "assertion failed: (con->gl)" at ui/console.c:985. */
extern const DisplayGLCtxOps winq_gl_ctx_ops;

/* DisplayChangeListener callbacks implemented in winq-present.c. */
void winq_present_gfx_switch(DisplayChangeListener *dcl,
                             DisplaySurface *new_surface);
void winq_present_gfx_update(DisplayChangeListener *dcl,
                             int x, int y, int w, int h);
void winq_present_scanout_texture(DisplayChangeListener *dcl,
                                  uint32_t backing_id,
                                  bool backing_y_0_top,
                                  uint32_t backing_width,
                                  uint32_t backing_height,
                                  uint32_t x, uint32_t y,
                                  uint32_t w, uint32_t h,
                                  void *d3d_tex2d);
void winq_present_scanout_disable(DisplayChangeListener *dcl);
void winq_present_gl_update(DisplayChangeListener *dcl,
                            uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* Redraws and presents whatever is current, without waiting for the guest.
 * Called from .dpy_refresh when updates are pending or the window was resized. */
void winq_present_frame(void);
/* Call on WM_SIZE: resets the retry limit used by presentation to converge
 * ANGLE's swap chain after a resize. Without it, that limit is exhausted once
 * per process instead of once per resize. */
void winq_present_nuova_dimensione(void);

/* True when the resolution in winq.geom comes from the guest scanout rather
 * than the boot framebuffer. See the comment on the function in
 * winq-present.c. */
bool winq_present_in_scanout(void);

/* --- the WGL path, i.e. the host DESKTOP OpenGL context (winq-wgl.c).
 *
 * Exists because of measurements: with ANGLE the guest gets ES 2.0 and median
 * frame time is 34 ms; with a desktop context -- which -display sdl gets via
 * WGL -- the guest gets ES 3.1 and median is 7 ms. See qemu/WGL.md and
 * qemu/PRESTAZIONI.md.
 *
 * WGL is the DEFAULT; fall back to ANGLE with WINQ_GL=angle, and fallback is
 * also automatic if the desktop context cannot be obtained. */
bool winq_wgl_attivo(void);
void winq_wgl_rinuncia(void);
bool winq_wgl_early_init(void);
bool winq_wgl_init(HWND hwnd);
bool winq_wgl_corrente(void);
void winq_wgl_swap(void);
bool winq_wgl_dimensione(int *w, int *h);
QEMUGLContext winq_wgl_ctx_create(DisplayGLCtx *dgc, QEMUGLParams *params);
void winq_wgl_ctx_destroy(DisplayGLCtx *dgc, QEMUGLContext ctx);
int winq_wgl_make_current(DisplayGLCtx *dgc, QEMUGLContext ctx);
QEMUGLContext winq_wgl_get_current(DisplayGLCtx *dgc);
#endif /* CONFIG_OPENGL */

#endif
