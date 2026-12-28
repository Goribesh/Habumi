/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-wgl.c -- the host DESKTOP OpenGL context, via WGL.
 *
 * WHY IT EXISTS, with the numbers that justify it. Measured with
 * qemu/scripts/misura-prestazioni.sh, same kernel and same workload, changing
 * ONLY the display backend:
 *
 *     winq (ANGLE/EGL, guest on ES 2.0)   median 34 ms, 13.6% janky, GPU 15 ms
 *     sdl  (WGL, guest on ES 3.1)         median  7 ms,  0.7% janky, GPU  4 ms
 *
 * Roughly five times faster. The chain is short: qemu_egl_init_dpy_win32 forces
 * DISPLAY_GL_MODE_ES on Windows (ui/egl-helpers.c:625-632), so every DESKTOP
 * context request from virglrenderer fails with EGL_BAD_MATCH, virgl falls back
 * to its own path, and the guest stays on ES 2.0 -- where Mesa emulates in
 * software what 3.x does in hardware.
 *
 * Failing is the right answer from ANGLE: returning an ES context disguised as
 * desktop would make vrend call functions that are absent. The mistake is
 * asking ANGLE for something ANGLE does not do.
 *
 * WHAT THE MACHINE GRANTS, measured before writing this file with
 * qemu/probe/sonda-wgl.c rather than assumed:
 *     VERSION  4.6 (Core Profile) Mesa 26.2.0-devel
 *     RENDERER D3D12 (Qualcomm(R) Adreno(TM) X1-85 GPU)
 *     4.6, 4.5, 4.3, 3.3, 3.2 core: all obtained
 *     SHARED 3.3 core context: obtained
 *     WGL_ARB_create_context, _profile, pixel_format, EXT_swap_control: all present
 *
 * Sharing is not a detail but the requirement everything rests on:
 * virglrenderer creates a context per guest GL context, and textures from
 * those contexts must be visible to our window context so we can present them.
 * In SDL that is SDL_GL_SHARE_WITH_CURRENT_CONTEXT (ui/sdl2-gl.c:152); here it
 * is the second argument to wglCreateContextAttribsARB.
 *
 * WHY IT IS NOT THE DEFAULT (historically). ANGLE was the path working at the
 * time, verified with the user's finger. Selected with WINQ_GL=wgl, keeping
 * angle as default until the A/B was approved: losing a working path to gain
 * performance would be a bad trade, and keeping both costs one branch. */
#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "ui/console.h"
#include "system/system.h"    /* display_opengl, which egl_init would set for us */
#include <epoxy/gl.h>         /* glGetString and its constants, via dynamic dispatch */
#include "winq.h"

#include <windows.h>

/* Declared by hand instead of pulling an extension header: QEMU does not ship
 * wglext.h, and the three constants we need fit in three lines. */
typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int *);
typedef BOOL (WINAPI *PFN_wglSwapIntervalEXT)(int);
typedef const char * (WINAPI *PFN_wglGetExtensionsStringARB)(HDC);

#define WGL_CONTEXT_MAJOR_VERSION_ARB    0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB    0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB     0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
/* WGL_ARB_context_flush_control. NONE is zero, which is a legal value:
 * that is why the attribute list closes with an extra pair instead of a
 * single trailing zero -- a zero in VALUE position terminates nothing,
 * a zero in KEY position does. */
#define WGL_CONTEXT_RELEASE_BEHAVIOR_ARB       0x2097
#define WGL_CONTEXT_RELEASE_BEHAVIOR_NONE_ARB  0x0000
#define WGL_CONTEXT_RELEASE_BEHAVIOR_FLUSH_ARB 0x2098

/* wgl* FUNCTIONS ARE LOADED BY HAND FROM opengl32.dll, NOT LINKED.
 *
 * Direct linking fails: "undefined symbol: __declspec(dllimport)
 * wglCreateContext", because QEMU links gdi32 and user32 -- which provide
 * GetDC, ChoosePixelFormat, and SwapBuffers -- but not opengl32, and has no
 * reason to: its GL path on Windows goes through ANGLE, which is EGL.
 *
 * We could add -lopengl32 to QEMU's link flags, and chose not to: it would
 * mean qemu/scripts/apply-winq-patches.sh, which today is a file copy plus two
 * meson lines, would also have to modify link configuration. An integration
 * that touches less reapplies cleanly to a new QEMU version without surprises.
 *
 * Runtime loading also has its own advantage: if opengl32 is missing -- or
 * lacks WGL -- we find out with our own message instead of an executable that
 * refuses to launch. */
static HGLRC (WINAPI *p_wglCreateContext)(HDC);
static BOOL (WINAPI *p_wglMakeCurrent)(HDC, HGLRC);
static BOOL (WINAPI *p_wglDeleteContext)(HGLRC);
static PROC (WINAPI *p_wglGetProcAddress)(LPCSTR);
static HGLRC (WINAPI *p_wglGetCurrentContext)(void);

static bool winq_wgl_carica(void)
{
    HMODULE m;

    if (p_wglCreateContext) {
        return true;
    }
    m = LoadLibraryW(L"opengl32.dll");
    if (!m) {
        error_report("winq/wgl: opengl32.dll cannot be loaded (%lu). On Windows ARM64 "
                     "desktop GL comes from OpenGLOn12, which is part of the system: "
                     "if it is missing, use ANGLE by removing WINQ_GL=wgl.", GetLastError());
        return false;
    }

#define CARICA(nome)                                                          \
    do {                                                                      \
        p_##nome = (void *)GetProcAddress(m, #nome);                           \
        if (!p_##nome) {                                                      \
            error_report("winq/wgl: %s missing from opengl32.dll", #nome);       \
            return false;                                                     \
        }                                                                     \
    } while (0)
    CARICA(wglCreateContext);
    CARICA(wglMakeCurrent);
    CARICA(wglDeleteContext);
    CARICA(wglGetProcAddress);
    CARICA(wglGetCurrentContext);
#undef CARICA
    return true;
}

static HDC winq_hdc;
static HGLRC winq_wctx;                  /* the context we present with */
static PFN_wglCreateContextAttribsARB winq_crea_attribs;

/* WGL IS THE DEFAULT, and ANGLE is the fallback. Switch back with WINQ_GL=angle.
 *
 * WHY THE DEFAULT CHANGED, with the measurements that decided it:
 *     launcher scroll            ANGLE 34 ms median, 13.6% janky
 *                                WGL    5 ms,         0.69%
 *     glmark2 2023.01            ANGLE 318, wins 3 of 29 tests
 *                                WGL   535, wins 26 of 29        (+68%)
 * plus user verification of image and touch, which no number replaces.
 *
 * WHY FALLBACK IS NOW AUTOMATIC, whereas before we refused it on purpose.
 * When WGL was opted in manually, failing silently would have been worse than
 * failing outright: you would measure ES 2.0 performance thinking you were
 * measuring desktop GL. As default, the trade flips -- a machine without
 * OpenGLOn12, or a driver that refuses a core profile, must not REFUSE TO
 * START over a performance choice. It falls back and says why.
 *
 * The state has three values, not two, and all are needed: -1 undecided,
 * 1 active, 0 disabled. Zero means ANGLE, whether by user choice or because
 * WGL failed, and once at zero there is no going back -- halfway through the
 * process lifetime the HDC pixel format has been fixed, and changing our mind
 * is impossible. */
static int winq_wgl_stato = -1;

bool winq_wgl_attivo(void)
{
    const char *v;

    if (winq_wgl_stato < 0) {
        v = getenv("WINQ_GL");
        winq_wgl_stato = (v && !strcmp(v, "angle")) ? 0 : 1;
        if (!winq_wgl_stato) {
        info_report("winq: WINQ_GL=angle, using ANGLE instead of desktop "
                    "OpenGL. The guest will stay on OpenGL ES 2.0.");
        }
    }
    return winq_wgl_stato == 1;
}

/* Call when WGL has failed: from here on we are on ANGLE, and every branch
 * must know it. Separate from winq_wgl_attivo because that one is a query and
 * this one is a decision, and mixing them is how contradictory state starts. */
void winq_wgl_rinuncia(void)
{
    winq_wgl_stato = 0;
}

/* Sets the pixel format on the window's HDC.
 *
 * MUST BE DONE ONCE AND FOR ALL, not when creating each context: Windows
 * rejects a second SetPixelFormat on the same HDC. Hence separating this
 * function from context creation.
 *
 * Assumes CS_OWNDC on the window class: without it, each GetDC can return a
 * different HDC, and the format set on one does not apply to another -- so
 * wglCreateContext fails on an apparently identical HDC. */
static bool winq_wgl_formato(HWND hwnd)
{
    PIXELFORMATDESCRIPTOR pfd = {0};
    int pf;

    winq_hdc = GetDC(hwnd);
    if (!winq_hdc) {
        error_report("winq/wgl: GetDC failed (%lu)", GetLastError());
        return false;
    }

    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    /* Depth and stencil: QEMU's 2D path does not use them, but the contexts
     * virglrenderer requests for the guest do -- Android composes with depth
     * testing enabled. Asking for them here costs nothing, and omitting them
     * would fail inside the guest, far from this line. */
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;

    pf = ChoosePixelFormat(winq_hdc, &pfd);
    if (!pf) {
        error_report("winq/wgl: ChoosePixelFormat finds no format with "
                     "OpenGL (%lu)", GetLastError());
        return false;
    }
    if (!SetPixelFormat(winq_hdc, pf, &pfd)) {
        error_report("winq/wgl: SetPixelFormat failed (%lu)", GetLastError());
        return false;
    }
    return true;
}

/* Creates a core context, trying from the highest version downward.
 * `condiviso` is the context to share objects with, or NULL. */
/* WGL_ARB_context_flush_control: REQUESTED, not forced from outside.
 *
 * WHAT CHANGED FROM BEFORE. Previously the same effect was obtained via
 * MESA_WGL_NO_FLUSH_WAIT=1, an env var that changed GL semantics under the feet
 * of anything running in this process. Now the context creator requests it via
 * the spec's attribute, and it applies ONLY to contexts that request it. The
 * env var remains in Mesa as a global override for A/B testing, not the normal
 * path.
 *
 * WHY WE CHECK THE EXTENSION. An unknown attribute makes
 * wglCreateContextAttribsARB fail with ERROR_INVALID_PARAMETER -- rightly:
 * that is what our implementation does on a value outside the two allowed.
 * On an opengl32.dll that does not expose it (the system one, or a Mesa
 * without our patches), requesting it blindly would leave us with no contexts
 * at all, i.e. no image. We check, and if absent stay silent: behavior stays
 * as before.
 *
 * WINQ_GL_FLUSH_WAIT=yes restores the wait without rebuilding; it is the
 * gl_flush_wait key from config.txt passed through here (see app/shell/vm.c). */
static bool winq_wgl_attesa_richiesta(void)
{
    static int acceso = -1;

    if (acceso < 0) {
        const char *v = getenv("WINQ_GL_FLUSH_WAIT");

        acceso = (v && *v == 'y') ? 1 : 0;
    }
    return acceso != 0;
}

static bool winq_wgl_ha_flush_control(void)
{
    static int presente = -1;

    if (presente < 0) {
        PFN_wglGetExtensionsStringARB p_estensioni =
            (PFN_wglGetExtensionsStringARB)(void *)
            p_wglGetProcAddress("wglGetExtensionsStringARB");
        const char *s = p_estensioni ? p_estensioni(winq_hdc) : NULL;

        presente = (s && strstr(s, "WGL_ARB_context_flush_control")) ? 1 : 0;
        info_report("winq/wgl: WGL_ARB_context_flush_control %s",
                    presente ? "available; contexts will request "
                               "CONTEXT_RELEASE_BEHAVIOR_NONE"
                             : "unavailable; keeping flush wait enabled");
    }
    return presente != 0;
}

static HGLRC winq_wgl_crea(HGLRC condiviso, int major, int minor)
{
    int attribs[] = {
        WGL_CONTEXT_MAJOR_VERSION_ARB, major,
        WGL_CONTEXT_MINOR_VERSION_ARB, minor,
        WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
        0, 0,   /* slot for the flush-control attribute */
        0
    };

    if (!winq_wgl_attesa_richiesta() && winq_wgl_ha_flush_control()) {
        attribs[6] = WGL_CONTEXT_RELEASE_BEHAVIOR_ARB;
        attribs[7] = WGL_CONTEXT_RELEASE_BEHAVIOR_NONE_ARB;
    }
    return winq_crea_attribs(winq_hdc, condiviso, attribs);
}

/* What can be done BEFORE the window exists, i.e. almost nothing.
 *
 * THE BUG THAT FORCED THIS SPLIT, worth recording because it produced no
 * error. winq_wgl_init was called from winq_present_early_init, which runs
 * before winq_create_window: winq.hwnd was still NULL, and GetDC(NULL) does
 * NOT fail -- it returns the DC of the ENTIRE SCREEN. On that DC
 * ChoosePixelFormat, SetPixelFormat, and wglCreateContextAttribsARB all
 * succeeded, the context came up as 4.6 core on D3D12, blit returned no
 * errors, and the framebuffers were COMPLETE.
 *
 * Only every SwapBuffers presented to the screen instead of our window, and
 * the window showed its class background brush: ALL-WHITE IMAGE, with every
 * counter reporting success. Reported by the user as "the image is all white",
 * the only symptom that existed.
 *
 * The lesson, shared with three other bugs in this project: an API that
 * accepts NULL and does something sensible with NULL is more dangerous than
 * one that fails.
 *
 * display_opengl must be raised HERE and no later: it is the switch QEMU uses
 * to decide whether the GL path exists, read between early_init and console
 * creation. On the EGL path egl_init raises it (ui/egl-helpers.c:733), at the
 * same point. */
bool winq_wgl_early_init(void)
{
    if (!winq_wgl_carica()) {
        return false;
    }
    display_opengl = 1;
    return true;
}

bool winq_wgl_init(HWND hwnd)
{
    HGLRC legacy;
    PFN_wglSwapIntervalEXT intervallo;
    const unsigned char *v;
    static const int versioni[][2] = { {4, 6}, {4, 5}, {4, 3}, {3, 3}, {3, 2} };
    size_t i;

    /* The window must EXIST. Without this check GetDC(NULL) returns the screen
     * DC and brings back the bug described above, which never announces itself. */
    if (!hwnd) {
        error_report("winq/wgl: winq_wgl_init called without a window. The context "
                     "must be created after winq_create_window, not in early_init.");
        return false;
    }
    if (!winq_wgl_carica() || !winq_wgl_formato(hwnd)) {
        return false;
    }

    /* THE REQUIRED TWO-STEP DANCE. wglGetProcAddress only works with a context
     * ALREADY current, so to obtain the pointer to wglCreateContextAttribsARB
     * -- the only way to request a core profile -- we first need a throwaway
     * legacy context. Not our detour: that is how WGL works, and every program
     * wanting modern GL on Windows repeats it. */
    legacy = p_wglCreateContext(winq_hdc);
    if (!legacy) {
        error_report("winq/wgl: wglCreateContext failed (%lu): no OpenGL "
                     "on this HDC", GetLastError());
        return false;
    }
    if (!p_wglMakeCurrent(winq_hdc, legacy)) {
        error_report("winq/wgl: wglMakeCurrent on the legacy context failed (%lu)",
                     GetLastError());
        p_wglDeleteContext(legacy);
        return false;
    }

    winq_crea_attribs = (PFN_wglCreateContextAttribsARB)(void *)
        p_wglGetProcAddress("wglCreateContextAttribsARB");
    if (!winq_crea_attribs) {
        error_report("winq/wgl: wglCreateContextAttribsARB is missing. Without it "
                     "a CORE profile cannot be requested, and that is the only thing "
                     "that vrend accepts as a desktop context. Try again without "
                     "WINQ_GL=wgl to go back to ANGLE.");
        p_wglMakeCurrent(NULL, NULL);
        p_wglDeleteContext(legacy);
        return false;
    }

    for (i = 0; i < ARRAY_SIZE(versioni) && !winq_wctx; i++) {
        winq_wctx = winq_wgl_crea(NULL, versioni[i][0], versioni[i][1]);
    }

    /* The legacy context can only be destroyed AFTER it stops being current:
     * wglDeleteContext on a current context does nothing and returns an error,
     * leaving the context alive forever. */
    p_wglMakeCurrent(NULL, NULL);
    p_wglDeleteContext(legacy);

    if (!winq_wctx) {
        error_report("winq/wgl: no core context obtained, from 4.6 down to 3.2. "
                     "Try again without WINQ_GL=wgl.");
        return false;
    }
    if (!p_wglMakeCurrent(winq_hdc, winq_wctx)) {
        error_report("winq/wgl: wglMakeCurrent on the core context failed (%lu)",
                     GetLastError());
        return false;
    }

    /* Vsync off. With synchronized swaps, SwapBuffers BLOCKS QEMU's main
     * thread until retrace -- and on that thread also run the message pump and
     * the main loop, so blocking there would stop input and timers. Cadence is
     * already driven by winq-window.c's heartbeat. */
    intervallo = (PFN_wglSwapIntervalEXT)(void *)
        p_wglGetProcAddress("wglSwapIntervalEXT");
    if (intervallo) {
        intervallo(0);
    }

    v = glGetString(GL_VERSION);
    info_report("winq/wgl: desktop context ready -- GL_VENDOR=%s "
                "GL_RENDERER=%s GL_VERSION=%s",
                (const char *)glGetString(GL_VENDOR),
                (const char *)glGetString(GL_RENDERER),
                v ? (const char *)v : "(null)");
    return true;
}

/* --- the four DisplayGLCtxOps, WGL variant ----------------------------------
 *
 * Same responsibilities as the qemu_egl_* ones they replace, and QEMUGLContext
 * is void* so it holds an HGLRC. */

QEMUGLContext winq_wgl_ctx_create(DisplayGLCtx *dgc, QEMUGLParams *params)
{
    HGLRC ctx;

    /* winq_wctx as share context: this line puts guest textures in reach of
     * the context we present with. Without it, the scanout texture would live
     * in a context ours cannot see, and the blit would draw nothing with no
     * errors. */
    ctx = winq_wgl_crea(winq_wctx, params->major_ver, params->minor_ver);
    if (!ctx) {
        /* Do not fall back to a lower version than requested: virglrenderer
         * walks down on its own (4.6, 4.5, ...), and handing it a lower
         * context would make it assume functions it does not have. Failing is
         * the right answer, as it was for ANGLE. */
        warn_report_once("winq/wgl: core context %d.%d refused (%lu); "
                         "virglrenderer will try a lower version",
                         params->major_ver, params->minor_ver, GetLastError());
    }
    return ctx;
}

void winq_wgl_ctx_destroy(DisplayGLCtx *dgc, QEMUGLContext ctx)
{
    if (ctx) {
        /* DETACH BEFORE DELETING, and on WGL this is not pedantry the way it
         * was on EGL.
         *
         * DIFFERENCE BETWEEN THE TWO APIs. eglDestroyContext on a current
         * context DEFERS destruction: the thread keeps a valid context, and
         * the caller -- unaware it destroyed what it is working on -- gets by.
         * wglDeleteContext deletes immediately and leaves the thread with NO
         * current context. This is the one line in this file that behaves
         * differently from the qemu_egl_* it replaces, and it is the one that
         * matters, because vrend_destroy_context() (vrend_renderer.c) does
         * exactly this: makes current the context it is about to destroy,
         * destroys it, and keeps cleaning up with glDelete*.
         *
         * WHAT CHANGES. Detaching does not give a context back to code that
         * keeps calling GL -- that is not the goal, and putting winq_wctx here
         * instead would be worse than the bug: calls would land in the
         * presentation context, succeed, and silently write to the wrong place.
         * The goal is EXPLICIT state: after this line nothing is current,
         * wglGetCurrentContext says so, and the next switch performs a real
         * make-current. The bookkeeping that must request it is the twin line
         * in vrend_destroy_context, which clears current_hw_ctx: without that,
         * the shortcut would skip make-current trusting a freed pointer.
         *
         * MEASURED: 86 GL calls "without a rendering context" per session
         * before the two fixes, with make-current never failing (failed=0 on
         * 237 samples/s) because nobody was calling it. */
        if (p_wglGetCurrentContext() == (HGLRC)ctx) {
            static bool detto;

            if (!detto) {
                detto = true;
                info_report("winq/wgl: deleting the CURRENT context -- detached "
                            "first, so that the state is explicit and the next "
                            "switch asks for a real make-current");
            }
            p_wglMakeCurrent(winq_hdc, NULL);
        }
        p_wglDeleteContext((HGLRC)ctx);
    }
}

/* A FAILED MAKE-CURRENT MUST NOT BE SILENT, and until now it was.
 *
 * THE BUG THAT PROMPTED THIS. Measured with MESA_DEBUG=1 enabled: 54 GL calls
 * in one session exit with "GL User Error:
 * glDeleteBuffers/glGenTextures/glTexStorage2D/glFenceSync called without a
 * rendering context", the first at 21.8 s after boot. glFenceSync without a
 * context returns NULL, virglrenderer reports "Failed to create fence sync
 * object", and whichever command happens to be in flight pays for everyone:
 * vrend_check_no_error() (vrend_decode.c:2141) finds the pending GL error and
 * turns a successful TRANSFER3D into EINVAL, the context is marked in error,
 * and virglrenderer stops executing its buffers. On screen: launcher icons
 * stop drawing, or the app using that context exits. One context at a time,
 * which is why PART of the graphics disappears rather than all of it.
 *
 * WHY NOBODY NOTICED. Three dropped return values in a row: this function
 * returned -1 silently; virgl_make_context_current
 * (hw/display/virtio-gpu-virgl.c) passes it up without a word; and
 * virglrenderer only asserts on that return for callback version >= 4 -- on
 * WGL the version stays 3 on purpose, and in release builds b_ndebug disables
 * asserts anyway. The failure was invisible by construction.
 *
 * WHAT IT MUST DISTINGUISH. Two causes share the same symptom and want
 * different fixes: (a) wglMakeCurrent FAILS -- expecting 170, ERROR_BUSY, i.e.
 * the context is current on another thread, caused by the single winq_hdc
 * (:120) shared between the main thread and the sync thread; (b) nobody calls
 * it at all on that path, meaning a make-current is missing in some resource
 * teardown branch. The "ok" count and the calling threads separate the two:
 * with Mesa complaining about context-less calls and failed=0, the answer is
 * (b).
 *
 * THE FIRST FAILURE IS ALWAYS PRINTED, without a switch: it is a real bug,
 * not a measurement curiosity, and today leaves no trace. The rest summarizes
 * PER SECOND like the other diagnostics in this tree -- this function is
 * called 2663 times/s under load, and one error_report per call costs 356 us
 * measured, more than an entire tick interval.
 *
 * COUNTERS ARE NON-ATOMIC, deliberately: multiple threads write them, but a
 * lost increment in a diagnostic does not change the conclusion (an order of
 * magnitude, not a unit), whereas a lock on a 2663 calls/s path would alter
 * what is being measured. */
#define WINQ_MC_THREAD_MAX 4
static unsigned long long winq_mc_ultimo_ms;
static unsigned winq_mc_ok, winq_mc_falliti, winq_mc_stacchi;
static unsigned long winq_mc_ultimo_errore, winq_mc_thread_fallito;
static unsigned long winq_mc_thread_id[WINQ_MC_THREAD_MAX];
static unsigned winq_mc_thread_conta[WINQ_MC_THREAD_MAX];

static bool winq_mc_diag(void)
{
    static int acceso = -1;

    if (acceso < 0) {
        const char *v = getenv("WINQ_MAKECURRENT_DIAG");

        acceso = (v && *v == '1') ? 1 : 0;
    }
    return acceso != 0;
}

/* Who calls, not total count: four slots suffice because the threads touching
 * GL in this process are the main thread, the window thread, and
 * virglrenderer's sync thread. A fifth onward is not counted, preferred over
 * guessing a bigger table. */
static void winq_mc_thread_segna(unsigned long id)
{
    int i;

    for (i = 0; i < WINQ_MC_THREAD_MAX; i++) {
        if (winq_mc_thread_id[i] == id) {
            winq_mc_thread_conta[i]++;
            return;
        }
        if (winq_mc_thread_id[i] == 0) {
            winq_mc_thread_id[i] = id;
            winq_mc_thread_conta[i] = 1;
            return;
        }
    }
}

int winq_wgl_make_current(DisplayGLCtx *dgc, QEMUGLContext ctx)
{
    static bool primo_fallimento = true;
    BOOL riuscita = p_wglMakeCurrent(winq_hdc, (HGLRC)ctx);
    unsigned long long adesso;

    /* p_wglMakeCurrent(hdc, NULL) is how you DETACH, and must be distinguished
     * from failure: QEMU passes NULL to release the context. */
    if (!riuscita) {
        winq_mc_ultimo_errore = GetLastError();
        winq_mc_thread_fallito = GetCurrentThreadId();
        winq_mc_falliti++;
        if (primo_fallimento) {
            primo_fallimento = false;
            error_report("winq/wgl: wglMakeCurrent(ctx=%p) FAILED (%lu) on thread "
                         "%lu -- from here on the GL of this thread runs with no "
                         "context, and the first command that pays for it will be "
                         "an innocent one",
                         (void *)ctx, winq_mc_ultimo_errore,
                         winq_mc_thread_fallito);
        }
    } else if (!ctx) {
        winq_mc_stacchi++;
    } else {
        winq_mc_ok++;
    }
    if (winq_mc_diag()) {
        winq_mc_thread_segna((unsigned long)GetCurrentThreadId());
    }

    adesso = GetTickCount64();
    if ((winq_mc_falliti || winq_mc_diag()) &&
        adesso - winq_mc_ultimo_ms >= 1000) {
        winq_mc_ultimo_ms = adesso;
        error_report("winq-mc/s: ok=%u failed=%u detached=%u last_error=%lu "
                     "failed_thread=%lu thread=[%lu:%u %lu:%u %lu:%u %lu:%u]",
                     winq_mc_ok, winq_mc_falliti, winq_mc_stacchi,
                     winq_mc_ultimo_errore, winq_mc_thread_fallito,
                     winq_mc_thread_id[0], winq_mc_thread_conta[0],
                     winq_mc_thread_id[1], winq_mc_thread_conta[1],
                     winq_mc_thread_id[2], winq_mc_thread_conta[2],
                     winq_mc_thread_id[3], winq_mc_thread_conta[3]);
        winq_mc_ok = 0;
        winq_mc_falliti = 0;
        winq_mc_stacchi = 0;
        winq_mc_thread_conta[0] = 0;
        winq_mc_thread_conta[1] = 0;
        winq_mc_thread_conta[2] = 0;
        winq_mc_thread_conta[3] = 0;
    }
    return riuscita ? 0 : -1;
}

QEMUGLContext winq_wgl_get_current(DisplayGLCtx *dgc)
{
    return p_wglGetCurrentContext();
}

/* --- presentation and size ------------------------------------------------- */

bool winq_wgl_corrente(void)
{
    if (!winq_wctx) {
        return false;
    }
    if (p_wglGetCurrentContext() == winq_wctx) {
        return true;
    }
    return p_wglMakeCurrent(winq_hdc, winq_wctx) != 0;
}

void winq_wgl_swap(void)
{
    SwapBuffers(winq_hdc);
}

/* The TRUE size of the drawing surface.
 *
 * With EGL this information came from eglQuerySurface, because ANGLE recreates
 * the swap chain inside eglSwapBuffers -- i.e. AFTER we drew -- so window and
 * surface could disagree for one frame.
 *
 * With WGL the problem does not exist in the same form: the default framebuffer
 * is the window's client area, and GetClientRect gives it directly. That is
 * why the re-arm latch (winq_riarmi) is not needed on this path -- though it
 * stays armed anyway, since it costs one comparison and disarming it would be
 * an unmeasured bet. */
bool winq_wgl_dimensione(int *w, int *h)
{
    RECT r;

    if (!GetClientRect(WindowFromDC(winq_hdc), &r)) {
        return false;
    }
    *w = r.right - r.left;
    *h = r.bottom - r.top;
    return *w > 0 && *h > 0;
}
