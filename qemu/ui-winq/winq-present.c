/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-present.c
 * The four GL context operations and presentation of the guest texture onto
 * our Win32 window.
 *
 * TWO responsibilities, not one, and the first was unexpected:
 *
 *  1. DisplayGLCtxOps (include/ui/console.h:279-288). virtio-gpu-gl-pci is not
 *     satisfied by the global display_opengl flag: when virglrenderer starts
 *     it asks QEMU for a real GL context via dpy_gl_ctx_create
 *     (hw/display/virtio-gpu-virgl.c:1315-1327 -> ui/console.c:981-985),
 *     which runs assert(con->gl). Without these four functions QEMU dies with
 *     "assertion failed: (con->gl)" a few lines into guest boot, measured
 *     three out of three times in Task 3. con->gl is populated only via
 *     qemu_console_set_display_gl_ctx(), which winq_init calls passing
 *     winq.dgc with these ops.
 *
 *  2. drawing the scanout texture onto the window.
 *
 * The context is shared, and not by luck: every context virglrenderer asks
 * for passes through here and is created with qemu_egl_create_context(...,
 * qemu_egl_rn_ctx) (ui/egl-context.c:5-26), i.e. in qemu_egl_rn_ctx's share
 * group; the context we present with is created the same way, in the same
 * share group. EGL/GL share groups are sets: two contexts each created sharing
 * with a third also share with each other, so the texture ID arriving in
 * dpy_gl_scanout_texture is valid in our context and no copy is needed. Same
 * scheme as ui/egl-headless.c:42-46 and ui/dbus.c:50. Runtime proof, not just
 * on paper, is printed once on the first texture: see winq_prova_texture().
 *
 * Do not hand-roll EGL where QEMU already has a wrapper: egl_init,
 * qemu_egl_init_surface_x11, qemu_egl_create_context/destroy/make_current,
 * egl_fb_*, qemu_gl_init_shader, surface_gl_*. File:line references are in the
 * comments at each call site.
 *
 * No threads: we draw on the main thread, inside QEMU callbacks, like
 * ui/sdl2-gl.c. A presentation thread would have to make the same context
 * current elsewhere, the very risk the spec asked us to avoid.
 *
 * No input here: this file knows nothing about WM_*. It only knows GL.
 */
#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "ui/console.h"
#include "ui/egl-helpers.h"
#include "ui/egl-context.h"
#include "ui/shader.h"
#include "winq.h"

/* Presentation state: lives here, not in WinqState, so no other module can
 * touch it. winq-window.c knows nothing about EGL. */
static EGLSurface winq_esurface;
static EGLContext winq_ectx;
static QemuGLShader *winq_gls;
static egl_fb winq_guest_fb = EGL_FB_INIT;   /* guest texture, as an FBO */
static egl_fb winq_win_fb = EGL_FB_INIT;     /* window framebuffer */
static DisplaySurface *winq_ds;              /* 2D path, when not in scanout */
static bool winq_scanout_mode;
static bool winq_y0_top;
static int winq_updates;                     /* 2D updates not yet shown */
static uint64_t winq_frames;                 /* presented frames, for diagnostics */

/* ------------------------------------------------------------------ */

/* Mode requested on the command line, remembered because fallback to ANGLE may
 * happen in winq_present_init -- after early_init returned -- and egl_init
 * still needs it then. */
static DisplayGLMode winq_mode;

#include "winq-rotate-gl.h"

bool winq_present_early_init(DisplayGLMode mode)
{
    Error *err = NULL;

    winq_mode = mode;

    /* egl_init (ui/egl-helpers.c:702-735) on WIN32 already does exactly what
     * is needed: qemu_egl_init_dpy_win32(EGL_DEFAULT_DISPLAY, mode) -- which
     * forces ES mode because that is what ANGLE supports
     * (ui/egl-helpers.c:625-629) -- then qemu_egl_init_ctx() for the root
     * context qemu_egl_rn_ctx, and sets display_opengl on its own. Same entry
     * point as ui/egl-headless.c:214 and ui/dbus.c:515: do not duplicate it
     * by hand. The first argument (rendernode) is ignored on Windows. */
    /* THE FORK. On the desktop path EGL is not initialized at all: the two
     * cannot coexist on the same HDC, because the pixel format is set once and
     * for all.
     *
     * Here we only load opengl32 and set display_opengl: the window does not
     * exist yet, and creating the context now is the exact cause of the
     * all-white-image bug. If even loading fails we give up immediately and
     * fall back to EGL without waiting for present_init. */
    if (winq_wgl_attivo()) {
        if (winq_wgl_early_init()) {
            return true;
        }
        error_printf("winq: falling back to ANGLE, and the guest will stay on "
                     "OpenGL ES 2.0.\n");
        winq_wgl_rinuncia();
    }

    if (!egl_init(NULL, mode, &err)) {
        error_reportf_err(err, "winq: EGL initialisation failed: ");
        error_printf("winq: the runtime ships ANGLE next to the executable: "
                     "check libEGL.dll and libGLESv2.dll in runtime/bin.\n"
                     "winq: alternatively use -display sdl.\n");
        return false;
    }
    return true;
}

bool winq_present_init(void)
{
    /* With WGL there is nothing EGL-related to do here, and the reason explains
     * how the two functions split. winq_present_early_init creates the host
     * context; this creates the context we PRESENT with plus the EGL surface
     * to present onto. On the WGL path those two objects do not exist
     * separately: the core context created by winq_wgl_init IS the
     * presentation context, already current, and the surface is the window's
     * client area -- WGL has no surface object to create.
     *
     * Found by running, not reading: the first attempt put the fork only in
     * early_init, so the WGL context came up cleanly (4.6 core, D3D12), only
     * for this function to ask ANGLE for a GLES 3.0 context and fail with
     * EGL_BAD_DISPLAY because no EGL display had been initialized. The error
     * message named ANGLE on a path that does not use ANGLE.
     *
     * Yet NOT everything here is EGL, and the first attempt got that wrong:
     * returning early also skipped qemu_gl_init_shader, leaving winq_gls NULL.
     * The failure hit three calls later as
     *     ERROR:../ui/console-gl.c:73:surface_gl_create_texture: assertion failed: (gls)
     * an assertion inside QEMU naming neither WGL nor shaders. The shader is
     * needed by ANY context: it is the program that draws the texture, not an
     * EGL detail.
     *
     * The shaders in ui/shader/ declare "#version 300 es", which is GLSL ES
     * 3.00, and a desktop CORE context accepts them because
     * ARB_ES3_compatibility has been core since OpenGL 4.3 -- and ours is 4.6.
     * Not a deduction: it is also what makes -display sdl possible, using the
     * same shaders on a desktop context. */
    if (winq_wgl_attivo()) {
        /* HERE the window exists -- proven by the line below on the EGL path
         * passing winq.hwnd to eglCreateWindowSurface -- so create the context
         * here. */
        if (winq_wgl_init(winq.hwnd)) {
            goto shader;
        }

        /* LATE FALLBACK, not a convenience. Since WGL became the default, a
         * driver that refuses a core profile must not block startup. EGL can
         * still be initialized here: egl_init does not need the window -- only
         * the surface does -- which is why winq_mode is remembered. */
        {
            Error *err2 = NULL;

            winq_wgl_rinuncia();
            error_printf("winq: desktop context not obtained, falling back to ANGLE. "
                         "The guest will stay on OpenGL ES 2.0.\n");
            if (!egl_init(NULL, winq_mode, &err2)) {
                error_reportf_err(err2, "winq: and EGL does not start either: ");
                error_printf("winq: check libEGL.dll and libGLESv2.dll in "
                             "runtime/bin, or use -display sdl.\n");
                return false;
            }
        }
    }

    /* GLES 3.0 rather than 2.0, deliberately. qemu_egl_init_ctx()
     * (ui/egl-helpers.c:672-700) creates the root context with
     * EGL_CONTEXT_CLIENT_VERSION 2, and under ES 2.0 two things we need do not
     * exist: glBlitFramebuffer, used by egl_fb_blit
     * (ui/egl-helpers.c:141-172), and the ui/shader/ shaders (.vert/.frag),
     * which declare "#version 300 es". Getting this wrong would give a black
     * window with no errors, so request the context explicitly and, if ANGLE
     * refuses, report why instead of drawing nothing. Go through
     * qemu_egl_create_context (ui/egl-context.c:5-26), the same function
     * serving virglrenderer below, so presentation and bridge contexts land in
     * the same share group. */
    static QEMUGLParams params = { .major_ver = 3, .minor_ver = 0 };

    winq_ectx = qemu_egl_create_context(&winq.dgc, &params, qemu_egl_rn_ctx);
    if (!winq_ectx) {
        error_report("winq: no GLES 3.0 context from ANGLE (%s). "
                     "It is needed for glBlitFramebuffer and for the shaders "
                     "\"#version 300 es\" of ui/shader/. Use -display sdl.",
                     qemu_egl_get_error_string());
        return false;
    }

    /* The name says x11 but the function has nothing X11-specific: it is
     * eglCreateWindowSurface + eglMakeCurrent on EGLNativeWindowType, with no
     * #ifdef, always compiled (ui/egl-helpers.c:469-489, declared unguarded in
     * include/ui/egl-helpers.h:62). On Windows EGLNativeWindowType is HWND. Use
     * it instead of hand-writing three lines of EGL:
     * qemu_egl_init_surface_win32, cited by the brief, does not exist in
     * 11.0.3 -- verified by grepping the whole tree. */
    winq_esurface = qemu_egl_init_surface_x11(winq_ectx,
                                              (EGLNativeWindowType)winq.hwnd);
    if (!winq_esurface) {
        error_report("winq: creating the EGL surface on the window "
                     "failed (%s). Use -display sdl.",
                     qemu_egl_get_error_string());
        return false;
    }

    /* The shader is only used by the 2D path (surface_gl_render_texture): the
     * scanout path uses glBlitFramebuffer and does not need it. Still create
     * it here, once, because creating it inside the first gfx_switch would
     * compile shaders in the middle of a guest update. */
shader:
    winq_gls = qemu_gl_init_shader();
    if (!winq_gls) {
        error_report("winq: qemu_gl_init_shader failed. Use -display sdl.");
        return false;
    }

    info_report("winq: %s ready, GL_VENDOR=%s GL_RENDERER=%s GL_VERSION=%s",
                winq_wgl_attivo() ? "WGL" : "EGL",
                (const char *)glGetString(GL_VENDOR),
                (const char *)glGetString(GL_RENDERER),
                (const char *)glGetString(GL_VERSION));
    return true;
}

/* Makes our context current on our surface. Must be redone on every entry:
 * between two of our callbacks virglrenderer makes one of its own contexts
 * current (dpy_gl_ctx_make_current), so we cannot assume which one is current
 * now. Same reason ui/sdl2-gl.c calls SDL_GL_MakeCurrent at the top of every
 * function. */
static bool winq_corrente(void)
{
    if (winq_wgl_attivo()) {
        return winq_wgl_corrente();
    }

    if (!winq_esurface) {
        return false;
    }
    if (!eglMakeCurrent(qemu_egl_display, winq_esurface, winq_esurface,
                        winq_ectx)) {
        error_report("winq: eglMakeCurrent failed: %s",
                     qemu_egl_get_error_string());
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* The four context operations                                        */

static bool winq_gl_is_compatible_dcl(DisplayGLCtx *dgc,
                                      DisplayChangeListener *dcl)
{
    /* Only our listener knows how to draw what this context produces.
     * Copy of sdl2_gl_is_compatible_dcl (ui/sdl2.c:831-836). */
    return dcl->ops == &winq_dcl_ops;
}

static QEMUGLContext winq_gl_ctx_create(DisplayGLCtx *dgc,
                                        QEMUGLParams *params)
{
    /* qemu_egl_rn_ctx as share context: this line puts the scanout texture in
     * the same share group as our surface, deciding that no copy is needed.
     * Identical to ui/egl-headless.c:42-46 and ui/spice-display.c:1043. */
    QEMUGLContext ctx;

    if (winq_wgl_attivo()) {
        return winq_wgl_ctx_create(dgc, params);
    }

    ctx = qemu_egl_create_context(dgc, params, qemu_egl_rn_ctx);

    if (!ctx) {
        /* MEASURED on this machine, and not a bug: virglrenderer requests
         * desktop OpenGL contexts 4.6, 4.5, ... 3.2 in sequence, and ANGLE
         * only implements GL ES, so qemu_egl_create_context maps them to ES
         * versions that do not exist (ES 4.x) or that ANGLE on D3D11 does not
         * offer (ES 3.2, max is 3.1): all EGL_BAD_MATCH. Failing is the right
         * response -- returning an ES context disguised as desktop 3.2 would
         * make vrend call functions that do not exist. virglrenderer notices
         * and falls back to its own EGL path using qemu_egl_display passed by
         * hw/display/virtio-gpu-virgl.c:1445-1447; scanout textures then
         * arrive from it. The price of that fallback -- guest GLES dropping
         * from 3.1 to 2.0 -- is measured and reported in Task 4's report: it
         * cannot be worked around from this file.
         * Print once: virglrenderer retries the whole ladder on every init,
         * and twenty identical lines would bury any useful message. */
        static bool detto;

        if (!detto) {
            detto = true;
            error_report("winq: ANGLE gives no desktop OpenGL contexts (the "
                         "first virglrenderer request was %d.%d: %s). "
                         "virglrenderer falls back to its own EGL path; "
                         "presentation works, but the guest gets GLES 2.0 "
                         "instead of 3.1. For the full desktop GL chain "
                         "use -display sdl.",
                         params->major_ver, params->minor_ver,
                         qemu_egl_get_error_string());
        }
    }
    return ctx;
}

/* Wrappers that select the path. We do not duplicate the ops tables because
 * winq_dcl_ops and winq_gl_ctx_ops are const and referenced elsewhere: a
 * branch inside four three-line functions costs less than two tables to keep
 * in sync. */
static void winq_ctx_destroy(DisplayGLCtx *dgc, QEMUGLContext ctx)
{
    if (winq_wgl_attivo()) {
        winq_wgl_ctx_destroy(dgc, ctx);
    } else {
        qemu_egl_destroy_context(dgc, ctx);
    }
}

static int winq_ctx_make_current(DisplayGLCtx *dgc, QEMUGLContext ctx)
{
    if (winq_wgl_attivo()) {
        return winq_wgl_make_current(dgc, ctx);
    }
    return qemu_egl_make_context_current(dgc, ctx);
}

const DisplayGLCtxOps winq_gl_ctx_ops = {
    .dpy_gl_ctx_is_compatible_dcl = winq_gl_is_compatible_dcl,
    .dpy_gl_ctx_create            = winq_gl_ctx_create,
    /* The other two are already written in QEMU and fine as-is:
     * ui/egl-context.c:28-31 and :33-43. Rewriting them would copy two lines. */
    .dpy_gl_ctx_destroy           = winq_ctx_destroy,
    .dpy_gl_ctx_make_current      = winq_ctx_make_current,
};

/* ------------------------------------------------------------------ */
/* Presentation                                                       */

/* The rectangle to draw into, with black bars where aspect ratios differ. The
 * same rectangle winq_win_to_guest uses to drop touches in the bars, because
 * it comes from the same function (winq-coord.c): image and touch agree by
 * construction, not by review.
 *
 * glViewport's y origin is at the bottom, the window's is at the top: that
 * makes no difference here because top and bottom bars are equal by
 * construction (the rectangle is centered). If centering ever becomes
 * asymmetric, this is the line to fix. */
/* MEASURED, unexpected: after a resize the first presented frame has the wrong
 * scale. ANGLE recreates the EGL surface swap chain when it notices the window
 * changed, and it notices inside eglSwapBuffers, i.e. AFTER we already drew:
 * the first draw lands in the old backbuffer, which is then shown scaled in
 * the new window. Observed symptom: two consecutive redraws, with no guest
 * frame in between, show two images at different scales.
 *
 * The fix is to ask EGL how big the surface ACTUALLY is, and if it still does
 * not match the window, queue another redraw. It converges on the next tick,
 * because the swap we just did is what resized the surface. The retry limit
 * exists so that if for some reason the two sizes never match (e.g. a DPI
 * rounding mismatch), we do not redraw at 30 Hz forever with an idle guest:
 * better an imperfect image than a busy GPU for nothing. */
/* Counter lives here, not in WinqState, because it is an internal detail of
 * this module: resizers do not need to know a retry limit exists, only that a
 * new resize began. Hence the function below. */
static int winq_riarmi;

/* Resets the retry limit: call when the window changes size, i.e. when a NEW
 * convergence starts.
 *
 * MEASURED by the final branch review, not by us: without this, `winq_riarmi`
 * was a PROCESS-wide latch instead of a per-resize one. It only reset when the
 * two sizes matched, so three unlucky resizes across the entire process
 * lifetime turned re-arming off forever, after which the final frame of any
 * drag could stay mis-scaled until the next message.
 *
 * Symptom reported by the user before the cause was found: "resizing does not
 * work very well". It had been blamed solely on the ~30 Hz refresh cycle --
 * true, but not the whole story. */
void winq_present_nuova_dimensione(void)
{
    winq_riarmi = 0;
}

static void winq_ricontrolla_dimensione(void)
{
    EGLint sw = 0, sh = 0;

    if (!eglQuerySurface(qemu_egl_display, winq_esurface, EGL_WIDTH, &sw) ||
        !eglQuerySurface(qemu_egl_display, winq_esurface, EGL_HEIGHT, &sh)) {
        return;
    }

    if (sw == winq.geom.win_w && sh == winq.geom.win_h) {
        winq_riarmi = 0;
        return;
    }
    if (getenv("WINQ_DIAG_RESIZE")) {
        info_report("winq resize: MISMATCH -- surface %dx%d against window "
                    "%dx%d, redraw_retries %d%s", (int)sw, (int)sh,
                    winq.geom.win_w, winq.geom.win_h, winq_riarmi,
                    winq_riarmi < 3 ? "" : " (EXHAUSTED: no more redraws)");
    }
    if (winq_riarmi < 3) {
        winq_riarmi++;
        winq.expose = true;
    }
}

/* THE VIEWPORT IS COMPUTED ON THE EGL SURFACE, NOT THE WINDOW. The difference
 * matters only during a resize, which is the exact moment the bug showed up.
 *
 * MEASURED, reported by the user: "resizing always has the first frame wrong".
 * Cause: ANGLE recreates the swap chain inside eglSwapBuffers, i.e. AFTER we
 * drew. Computing the viewport from winq.geom -- the window size WM_SIZE
 * already updated -- drew for a surface larger or smaller than what actually
 * existed, so the result looked badly scaled. winq_ricontrolla_dimensione
 * noticed and queued a redraw, but AFTER: one mis-scaled frame was always
 * visible.
 *
 * Querying the size BEFORE drawing never gets the scale wrong. At most for one
 * tick you see content at the old size, which is correct and undistorted --
 * and re-arming converges the geometry on the next tick.
 *
 * TOUCH continues using winq.geom, and must: WM_POINTER coordinates are in
 * window client space. During a resize the two can disagree for one tick and a
 * touch in that instant lands a few pixels off -- an acceptable price versus a
 * distorted image on every drag.
 *
 * If eglQuerySurface fails, fall back to winq.geom: our best estimate, and
 * what we did before. */
static void winq_viewport(int *x, int *y, int *w, int *h)
{
    WinqGeom g = winq.geom;
    double dx, dy, dw, dh;
    EGLint sw = 0, sh = 0;

    if (winq_wgl_attivo()) {
        int ww, wh;
        /* With WGL the default framebuffer IS the client area, and
         * GetClientRect returns it directly: there is no ANGLE swap chain
         * recreated inside swap, i.e. after we drew. */
        if (winq_wgl_dimensione(&ww, &wh)) {
            g.win_w = ww;
            g.win_h = wh;
        }
    } else if (winq_esurface != EGL_NO_SURFACE &&
        eglQuerySurface(qemu_egl_display, winq_esurface, EGL_WIDTH, &sw) &&
        eglQuerySurface(qemu_egl_display, winq_esurface, EGL_HEIGHT, &sh) &&
        sw > 0 && sh > 0) {
        g.win_w = sw;
        g.win_h = sh;
    }

    if (getenv("WINQ_DIAG_RESIZE")) {
        static int pw, ph, psw, psh;

        if (pw != winq.geom.win_w || ph != winq.geom.win_h ||
            psw != (int)sw || psh != (int)sh) {
            pw = winq.geom.win_w;
            ph = winq.geom.win_h;
            psw = (int)sw;
            psh = (int)sh;
            info_report("winq resize: window %dx%d surface %dx%d "
                        "guest %dx%d redraw_retries %d",
                        winq.geom.win_w, winq.geom.win_h, (int)sw, (int)sh,
                        winq.geom.guest_w, winq.geom.guest_h, winq_riarmi);
        }
    }

    if (!winq_guest_rect(&g, &dx, &dy, &dw, &dh)) {
        *x = 0;
        *y = 0;
        *w = g.win_w > 0 ? g.win_w : 1;
        *h = g.win_h > 0 ? g.win_h : 1;
        return;
    }
    *x = (int)(dx + 0.5);
    *y = (int)(dy + 0.5);
    *w = (int)(dw + 0.5);
    *h = (int)(dh + 0.5);
}

/* Counts frames and logs one on each power of ten: 1, 10, 100, 1000...
 * At most a handful of lines per session, and the only measurable proof that
 * frames are really arriving -- from the screen you cannot distinguish
 * "image still because the guest is still" from "presentation dead". */
static void winq_conta_frame(const char *percorso)
{
    uint64_t n = ++winq_frames;
    uint64_t p = 1;

    while (p < n) {
        p *= 10;
    }
    if (p == n) {
        info_report("winq: frame %" PRIu64 " presented (%s)", n, percorso);
    }
}

/* Runtime proof that the guest texture is usable from our context. Printed
 * once, on the first scanout texture.
 *
 * How to read it: egl_fb_setup_for_tex just attached backing_id as
 * COLOR_ATTACHMENT0 of an FBO created IN OUR context. If the ID did not
 * belong to our share group, glIsTexture would return 0 and the FBO status
 * would not be COMPLETE (0x8CD5): it would be INCOMPLETE_ATTACHMENT (0x8CD6).
 * That is the case where, per the spec, winq-present.c needs rethinking --
 * otherwise the symptom is a black window with not a single error. */
static void winq_prova_texture(uint32_t backing_id, void *d3d_tex2d)
{
    GLenum stato = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    GLboolean nostra = glIsTexture(backing_id);
    GLenum errore = glGetError();

    info_report("winq: first scanout texture id=%u: glIsTexture=%d "
                "fbo_status=0x%x (0x8CD5=COMPLETE) glGetError=0x%x "
                "d3d_tex2d=%p",
                backing_id, (int)nostra, (unsigned)stato, (unsigned)errore,
                d3d_tex2d);

    if (!nostra || stato != GL_FRAMEBUFFER_COMPLETE) {
        error_report("winq: the guest scanout texture is NOT usable "
                     "from the presentation context: the share groups do not "
                     "match. The window would stay black with no other "
                     "errors. Use -display sdl and report it.");
    }
}

static void winq_modo_scanout(bool acceso)
{
    if (winq_scanout_mode == acceso) {
        return;
    }
    winq_scanout_mode = acceso;
    if (!acceso) {
        /* Leaving scanout, the guest texture is no longer ours to look at, and
         * the 2D surface must be recreated: copy of sdl2_set_scanout_mode
         * (ui/sdl2-gl.c:35-49). */
        egl_fb_destroy(&winq_guest_fb);
        if (winq_ds) {
            surface_gl_destroy_texture(winq_gls, winq_ds);
            surface_gl_create_texture(winq_gls, winq_ds);
            winq_updates++;
        }
    }
}

void winq_present_scanout_texture(DisplayChangeListener *dcl,
                                  uint32_t backing_id,
                                  bool backing_y_0_top,
                                  uint32_t backing_width,
                                  uint32_t backing_height,
                                  uint32_t x, uint32_t y,
                                  uint32_t w, uint32_t h,
                                  void *d3d_tex2d)
{
    static bool provata;

    if (!winq_corrente()) {
        return;
    }

    winq_y0_top = backing_y_0_top;
    /* w/h and not backing_w/h: this is the visible piece of texture, and the
     * space in which the guest expects touch coordinates. */
    winq.geom.guest_w = w;
    winq.geom.guest_h = h;

    /* THE INVARIANT THESE TWO LINES ASSUME, now stated explicitly.
     *
     * guest_w/h take the VISIBLE scanout (w/h), whereas egl_fb_blit below
     * uses the ENTIRE backing as source rectangle (backing_width/height) --
     * same as ui/sdl2-gl.c, where this path was copied from. The two match
     * only if the device advertises a scanout covering its whole backing,
     * starting at (0,0).
     *
     * If they did not match, image and touch would diverge in OPPOSITE
     * directions: the whole backing would be drawn scaled into the window,
     * while finger coordinates mapped only onto the visible rectangle. A
     * symmetric bug is the hardest to spot by eye, because everything looks
     * right except where the finger lands.
     *
     * With virtio-gpu-gl this has never been observed. Still, final review
     * noted the invariant was ASSUMED without even a check, and an unspoken
     * assumption is the one the next reader does not know to verify. Warn once
     * instead of asserting: a warning keeps the emulator usable and names the
     * cause, whereas an abort would turn a coordinate mismatch into a dead VM. */
    if (x != 0 || y != 0 || w != backing_width || h != backing_height) {
        warn_report_once("winq: the visible scanout (%ux%u at +%u+%u) does not cover "
                         "the whole backing (%ux%u). Drawing uses the backing while "
                         "touch uses the scanout: the coordinates will diverge.",
                         w, h, x, y, backing_width, backing_height);
    }

    if (!provata) {
        /* Drain the GL error queue BEFORE binding the texture, so the test's
         * glGetError reflects our binding and not an error left behind by
         * someone else. Without this, the first measurement reported
         * GL_INVALID_ENUM (0x500) that did not come from here, which could
         * have led to the opposite conclusion. */
        while (glGetError() != GL_NO_ERROR) {
            /* nothing: discard */
        }
    }

    winq_modo_scanout(true);
    egl_fb_setup_for_tex(&winq_guest_fb, backing_width, backing_height,
                         backing_id, false);

    if (!provata) {
        provata = true;
        winq_prova_texture(backing_id, d3d_tex2d);
    }
}

/* True when the guest is presenting from its 3D scanout, i.e. when the
 * resolution in winq.geom is what the guest driver PROGRAMMED -- not the boot
 * framebuffer QEMU shows beforehand, nor placeholders like "Display output is
 * not active".
 *
 * Used by winq_annuncia_frequenza because of a measured bug: announcing the 2D
 * path's geometry told the guest "you are 640x480", the boot framebuffer size,
 * and Android stayed there -- "wm size" reported "Physical size: 640x480".
 * QemuUIInfo carries geometry and refresh rate together and cannot send only
 * the latter: with width or height zero virtio-gpu DISABLES the output
 * (hw/display/virtio-gpu-base.c:116-120). */
bool winq_present_in_scanout(void)
{
    return winq_scanout_mode;
}

void winq_present_scanout_disable(DisplayChangeListener *dcl)
{
    if (!winq_corrente()) {
        return;
    }
    winq_modo_scanout(false);
}

/* winq: PRESENTATION COST, gated behind WINQ_PRESENT_DIAG or WINQ_GPU_DIAG.
 *
 * WHY IT EXISTS. The shim counting GL calls lives inside virglrenderer;
 * presentation sits here in QEMU, and no diagnostic had ever counted it. It
 * is the only GL work running once per frame that had never been measured -- a
 * blind spot, not a ruled-out suspect.
 *
 * Worth inspecting because two solid hypotheses already fell to measurement:
 * kernel Unlocks are NOT context switches (cut 4x, unlocks down only 1.5x)
 * and NOT resource churn (create and unref at zero under load, five fixed
 * IDs). That leaves 25 Unlocks and 3 paging calls per frame unaccounted for.
 * History in qemu/PRESTAZIONI.md.
 *
 * The three measured buckets are the three things this path does per frame:
 *   - corrente: winq_corrente(), a wglMakeCurrent to the presentation context.
 *     Note that it is a DIFFERENT context from virglrenderer's, so each frame
 *     adds one that the other side's counter cannot see;
 *   - blit: egl_fb_setup_default + egl_fb_blit, i.e. glClear + glBlitFramebuffer;
 *   - swap: SwapBuffers, which can be expensive on D3D12.
 *
 * Clock: g_get_monotonic_time(), microseconds -- ample for tens or hundreds
 * of microseconds, with no new dependencies. */
static int64_t winq_pres_corrente_us, winq_pres_blit_us, winq_pres_swap_us;
static unsigned long winq_pres_giri;
static int64_t winq_pres_inizio;

static bool winq_pres_diag(void)
{
    static int acceso = -1;

    if (acceso < 0) {
        acceso = (getenv("WINQ_PRESENT_DIAG") || getenv("WINQ_GPU_DIAG")) ? 1 : 0;
    }
    return acceso == 1;
}

static void winq_pres_riepilogo(int64_t ora)
{
    if (!winq_pres_inizio) {
        winq_pres_inizio = ora;
        return;
    }
    if (ora - winq_pres_inizio < 1000000) {
        return;
    }
    error_report("winq-present/s: window=%lld us frame=%lu make_current=%lld us blit=%lld us "
                 "swap=%lld us total=%lld us",
                 (long long)(ora - winq_pres_inizio), winq_pres_giri,
                 (long long)winq_pres_corrente_us,
                 (long long)winq_pres_blit_us, (long long)winq_pres_swap_us,
                 (long long)(winq_pres_corrente_us + winq_pres_blit_us +
                             winq_pres_swap_us));
    winq_pres_corrente_us = winq_pres_blit_us = winq_pres_swap_us = 0;
    winq_pres_giri = 0;
    winq_pres_inizio = ora;
}

static void winq_disegna_scanout(void)
{
    int vx, vy, vw, vh;

    if (!winq_guest_fb.framebuffer) {
        return;   /* no texture yet: leave the window as is */
    }
    {
        int64_t t0 = winq_pres_diag() ? g_get_monotonic_time() : 0;
        bool ok = winq_corrente();

        if (t0) {
            winq_pres_corrente_us += g_get_monotonic_time() - t0;
        }
        if (!ok) {
            return;
        }
    }

    winq_viewport(&vx, &vy, &vw, &vh);
    /* egl_fb_setup_default(fb, w, h, x, y) describes the default framebuffer
     * (id 0, i.e. the window) and the destination rectangle; egl_fb_blit
     * (ui/egl-helpers.c:141-172) runs glClear -- clearing the bars -- and then
     * glBlitFramebuffer scaling into that rectangle. No shader and no memory
     * copy: same path as sdl2_gl_scanout_flush (ui/sdl2-gl.c:233-254), with
     * only the bars added (SDL uses 0,0 and stretches). */
    {
        int64_t t0 = winq_pres_diag() ? g_get_monotonic_time() : 0;

        egl_fb_setup_default(&winq_win_fb, vw, vh, vx, vy);
        if (!winq.geom.rotation ||
            !winq_rotate_draw(winq_guest_fb.texture, !winq_y0_top,
                              vx, vy, vw, vh)) {
            egl_fb_blit(&winq_win_fb, &winq_guest_fb, !winq_y0_top);
        }
        if (t0) {
            winq_pres_blit_us += g_get_monotonic_time() - t0;
        }
    }

    /* TEMPORARY DIAGNOSTIC, for the "all-white image" bug on WGL.
     *
     * Measures at BOUNDARIES instead of one guess per boot. The read-back
     * pixel is the decisive line: it tells whether blit wrote into the window
     * framebuffer. Pure white means the back buffer was never touched, because
     * glClear in a fresh context uses black -- so white cannot come from us.
     * The other lines tell which boundary gave way. */
    if (getenv("WINQ_DIAG_WGL")) {
        static int chiamate;

        /* Sample AFTER boot too, not only the first frames: during boot the
         * guest screen is legitimately black, so a black pixel in the first
         * three frames does not distinguish "the blit writes nothing" from
         * "nothing to write yet". The first version sampled only those and
         * produced three identical lines that decided nothing. */
        chiamate++;
        if (chiamate <= 3 || chiamate % 300 == 0) {
            GLenum err = glGetError();
            GLint fb_letto = 0, fb_scritto = 0;
            GLenum st_r, st_w;
            unsigned char px[4] = {9, 9, 9, 9};

            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fb_letto);
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb_scritto);
            st_r = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
            st_w = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
            /* REBIND READ FRAMEBUFFER TO 0 BEFORE READING; the first version
             * of this diagnostic did not: egl_fb_blit leaves
             * GL_READ_FRAMEBUFFER bound to the SOURCE, so glReadPixels read
             * the guest texture thinking it was reading the window. A
             * measurement measuring the wrong thing is worse than none.
             *
             * Center of the DESTINATION rectangle, not the window: inside the
             * black bars you would read black even on a successful blit. */
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glReadPixels(vx + vw / 2, vy + vh / 2, 1, 1,
                         GL_RGBA, GL_UNSIGNED_BYTE, px);
            info_report("winq/diag: frame %d blit err=0x%x read=%d(st 0x%x) "
                        "write=%d(st 0x%x) dest=%d,%d %dx%d "
                        "guest_fb=%u %ux%u pixel=%u,%u,%u,%u read_error=0x%x",
                        chiamate, err, fb_letto, st_r, fb_scritto, st_w,
                        vx, vy, vw, vh,
                        winq_guest_fb.framebuffer,
                        winq_guest_fb.width, winq_guest_fb.height,
                        px[0], px[1], px[2], px[3], glGetError());
        }
    }
    {
        int64_t t0 = winq_pres_diag() ? g_get_monotonic_time() : 0;

        if (winq_wgl_attivo()) {
            winq_wgl_swap();
        } else {
            eglSwapBuffers(qemu_egl_display, winq_esurface);
        }
        if (t0) {
            int64_t ora = g_get_monotonic_time();

            winq_pres_swap_us += ora - t0;
            winq_pres_giri++;
            winq_pres_riepilogo(ora);
        }
    }
    winq_ricontrolla_dimensione();
    winq_conta_frame("scanout");
}

/* .dpy_gl_update: here the device says "the frame is ready, show it".
 * Same role as sdl2_gl_scanout_flush. */
void winq_present_gl_update(DisplayChangeListener *dcl,
                            uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    if (!winq_scanout_mode) {
        return;
    }
    winq_segnala_attivita();
    winq_disegna_scanout();
}

/* ------------------------------------------------------------------ */
/* 2D path: the surface QEMU draws in memory.
 *
 * Also needed with virtio-gpu-gl: before the guest driver enables 3D scanout,
 * and whenever QEMU substitutes the surface with a placeholder ("Display
 * output is not active", "This VM has no graphic display device" --
 * ui/console.c:264-278). Without this path the window would be black at all
 * those moments, the very times you need to read a message. Copy of the
 * non-scanout branch of ui/sdl2-gl.c. */

/* True when winq_ds was replaced while its texture could not be created
 * because the context was not current. Retried at the first useful use.
 *
 * WHY IT EXISTS. Found in final review. gfx_switch's error branch replaced
 * winq_ds and returned: the old surface's texture leaked with nothing naming
 * it, and the new one had none. From then on surface_gl_update_texture worked
 * on a surface with texture 0 and qemu_gl_run_texture_blit drew nothing:
 * PERMANENT BLACK WINDOW with not a single error printed, and the only escape
 * was a scanout_disable redoing the round trip.
 *
 * We cannot simply refuse the switch: the old surface is about to be freed by
 * QEMU and keeping its pointer would be a use-after-free, worse than a black
 * window. Accept the switch and defer the GL work, the only part impossible
 * without a context. */
static bool winq_ds_senza_texture;

/* Creates the deferred texture, if one is pending and we can now. Called from
 * every path about to USE winq_ds: that is where having a texture becomes
 * necessary, hence the right place to ensure it. */
static void winq_ds_recupera(void)
{
    if (!winq_ds_senza_texture || !winq_ds || !winq_corrente()) {
        return;
    }
    if (!winq_scanout_mode) {
        winq.geom.guest_w = surface_width(winq_ds);
        winq.geom.guest_h = surface_height(winq_ds);
    }
    surface_gl_create_texture(winq_gls, winq_ds);
    winq_ds_senza_texture = false;
    winq_segnala_attivita();
    winq_updates++;
    info_report("winq: 2D surface texture created late, "
                "the context was not current at the surface change");
}

void winq_present_gfx_switch(DisplayChangeListener *dcl,
                             DisplaySurface *new_surface)
{
    winq_segnala_attivita();
    if (!winq_corrente()) {
        /* Without a context we cannot destroy the old texture: the leak is
         * unavoidable and costs one surface, whereas the pointer must still be
         * updated so we do not hold one QEMU is freeing. */
        winq_ds = new_surface;
        winq_ds_senza_texture = (new_surface != NULL);
        return;
    }

    surface_gl_destroy_texture(winq_gls, winq_ds);
    winq_ds = new_surface;
    winq_ds_senza_texture = false;
    if (!winq_ds) {
        return;
    }

    if (!winq_scanout_mode) {
        winq.geom.guest_w = surface_width(winq_ds);
        winq.geom.guest_h = surface_height(winq_ds);
    }
    surface_gl_create_texture(winq_gls, winq_ds);
    winq_updates++;
}

void winq_present_gfx_update(DisplayChangeListener *dcl,
                             int x, int y, int w, int h)
{
    if (!winq_ds || !winq_corrente()) {
        return;
    }
    winq_ds_recupera();
    surface_gl_update_texture(winq_gls, winq_ds, x, y, w, h);
    winq_segnala_attivita();
    winq_updates++;
}

static void winq_disegna_superficie(void)
{
    if (!winq_ds || !winq_corrente()) {
        return;
    }
    winq_ds_recupera();

    /* surface_gl_setup_viewport (ui/console-gl.c:191-212) computes the bars on
     * its own, with the same rule as winq_guest_rect. */
    /* Explicitly return to the window framebuffer: leaving scanout leaves the
     * guest texture's FBO bound, and drawing into it would produce no error --
     * just a black window. */
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (winq.geom.rotation) {
        int x, y, w, h;
        winq_viewport(&x, &y, &w, &h);
        if (winq_rotate_draw(winq_ds->texture, true, x, y, w, h)) {
            goto swap;
        }
    }
    surface_gl_setup_viewport(winq_gls, winq_ds,
                              winq.geom.win_w, winq.geom.win_h);
    /* qemu_gl_run_texture_blit draws the CURRENTLY BOUND texture, not one
     * passed as an argument (ui/shader.c:73-80): between our update and this
     * draw virglrenderer may have bound something else in its context, so
     * rebind here instead of trusting it. */
    glBindTexture(GL_TEXTURE_2D, winq_ds->texture);
    surface_gl_render_texture(winq_gls, winq_ds);
swap:
    if (winq_wgl_attivo()) {
        winq_wgl_swap();
    } else {
        eglSwapBuffers(qemu_egl_display, winq_esurface);
    }
    winq_ricontrolla_dimensione();
    winq_conta_frame("2D surface");
}

/* ------------------------------------------------------------------ */

/* Called from .dpy_refresh. Does not redraw on every clock tick: in scanout
 * mode the device announces each frame with .dpy_gl_update, and redrawing at
 * 33 Hz with nothing new from the guest would waste GPU -- same choice as
 * sdl2_gl_refresh (ui/sdl2-gl.c:112-124), which presents only if
 * scon->updates. That leaves resize or expose, where content is unchanged but
 * the rectangle changed. */
void winq_present_frame(void)
{
    bool riesposta = winq.expose;

    winq.expose = false;

    if (winq_scanout_mode) {
        if (riesposta) {
            winq_disegna_scanout();
        }
        return;
    }
    if (winq_updates || riesposta) {
        winq_updates = 0;
        winq_disegna_superficie();
    }
}
