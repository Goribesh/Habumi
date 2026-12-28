/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* dpi.c -- DPI awareness and the scaling that follows from it.
 *
 * WHY IT EXISTS. This machine's screen is 2880x1920. A process that does not
 * declare DPI awareness sees 1440x960 -- MEASURED, not inferred:
 * GetSystemMetrics returns 1440x960 to a non-aware process and 2880x1920 to a
 * per-monitor-v2 one, on the same machine at the same time. Windows lies to
 * it, the process draws in that reduced space, and then the system upscales by
 * 2x what it drew. That is TWO scalings in a row, and the second one is what
 * blurs. Declaring awareness gives the window real pixels and leaves a single
 * scaling step.
 *
 * WHY GetProcAddress AND NOT DIRECT LINKING. SetProcessDpiAwarenessContext has
 * existed since Windows 10 1703, GetDpiForWindow and GetDpiForSystem since
 * 1607. Linking them directly would put three user32.dll imports into the
 * executable, and on a Windows lacking them the loader rejects the ENTIRE
 * process before it executes a line: the fallback would not be "blurry", it
 * would be "won't start". Resolving them at runtime costs three GetProcAddress
 * calls and leaves the product usable, just blurry as before -- while SAYING
 * so, see dpi_esito. Same reason wgl* functions are loaded at runtime.
 *
 * WHY NOT A MANIFEST, which would be sturdier because it applies before any
 * code runs: it would require touching QEMU's build configuration for the other
 * executable, and qemu/scripts/apply-winq-patches.sh is today just a file copy
 * plus a two-spot patch. A graft that touches fewer things reapplies cleanly
 * onto a new QEMU version without surprises.
 *
 * WHY PER-MONITOR-V2 AND NOT SYSTEM-AWARE. Decided after seeing the cost of
 * deferring: with system-aware the geometry code would assume a fixed scale,
 * and grafting per-monitor later would cost more than doing it now. The extra
 * code is small -- a different constant and a WM_DPICHANGED handler per window
 * -- because both windows already have a resize path to build on. */
#include <stdio.h>
#include <windows.h>
#include "shell.h"

/* Win32 reference DPI: at 96 one logical pixel equals one physical pixel. */
#define DPI_RIFERIMENTO 96

/* BOOL, not DPI_AWARENESS_CONTEXT: SetTHREADDpiAwarenessContext is the one
 * that returns the previous context. With the wrong type the result would be
 * tested as a pointer, and on AArch64 the upper 32 bits of x0 after a BOOL
 * return are unspecified: a FALSE with garbage upstairs would take the success
 * branch and the log would claim the opposite of the truth. */
typedef BOOL (WINAPI *FnImpostaContesto)(DPI_AWARENESS_CONTEXT);
typedef UINT (WINAPI *FnDpiFinestra)(HWND);
typedef UINT (WINAPI *FnDpiSistema)(void);

/* Initial value is intentionally non-empty: if someone dumps dpi_esito() into
 * the log without having called dpi_dichiara(), the line states what the bug
 * is instead of saying nothing. */
static char dpi_riga[256] =
    "DPI: dpi_dichiara() was never called, the window will stay blurry";
static FnDpiFinestra dpi_fn_finestra;
static FnDpiSistema dpi_fn_sistema;

void dpi_dichiara(void)
{
    HMODULE u = GetModuleHandleA("user32.dll");
    FnImpostaContesto imposta;

    if (!u) {
        snprintf(dpi_riga, sizeof(dpi_riga),
                 "DPI: user32.dll not reachable (%lu), continuing WITHOUT "
                 "awareness: the window stays blurry as before",
                 GetLastError());
        return;
    }

    /* Both getters are resolved anyway, even if the declaration fails: without
     * awareness GetDpiForWindow returns 96, the right value for a process
     * Windows is lying to. So the rest of the code needs no second case. */
    dpi_fn_finestra = (FnDpiFinestra)(void *)GetProcAddress(u,
                                                           "GetDpiForWindow");
    dpi_fn_sistema = (FnDpiSistema)(void *)GetProcAddress(u,
                                                          "GetDpiForSystem");

    imposta = (FnImpostaContesto)(void *)
        GetProcAddress(u, "SetProcessDpiAwarenessContext");
    if (!imposta) {
        snprintf(dpi_riga, sizeof(dpi_riga),
                 "DPI: SetProcessDpiAwarenessContext is not there (Windows 10 "
                 "1703), continuing WITHOUT awareness: the product stays "
                 "usable, just blurry as before");
        return;
    }
    if (imposta(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        snprintf(dpi_riga, sizeof(dpi_riga),
                 "DPI: declared per-monitor-v2, the window will get physical "
                 "pixels and there is a single scaling step");
        return;
    }
    /* THE FALLBACK, and what it is really worth. SetProcessDpiAwarenessContext
     * and the v2 context arrived together in Windows 10 1703, so this branch
     * does not cover an older Windows -- it covers the case where the function
     * exists and refuses THAT context, the only way it can fail without being
     * missing. It costs three lines and keeps the product crisp instead of
     * blurry, so we keep it; we do not pretend it gives compatibility it does
     * not. */
    if (imposta(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE)) {
        snprintf(dpi_riga, sizeof(dpi_riga),
                 "DPI: per-monitor-v2 refused; using system-aware as a "
                 "fallback: pixels are physical, but moving to a screen with "
                 "a different scale will not update the DPI");
        return;
    }
    {
        DWORD err = GetLastError();

        /* ERROR_ACCESS_DENIED (5): SetProcessDpiAwarenessContext fails this
         * way when process awareness was ALREADY set by someone else (in this
         * executable there is no "someone else" today, but the function does
         * not know that and returns the same error). In that case the process
         * IS aware, and this message must not be read as "blurry": it would
         * only be blurry on a different error. */
        if (err == ERROR_ACCESS_DENIED) {
            snprintf(dpi_riga, sizeof(dpi_riga),
                     "DPI: no awareness accepted (%lu): "
                     "ERROR_ACCESS_DENIED means it was already set by "
                     "someone else, so the process IS aware, not "
                     "blurry", err);
        } else {
            snprintf(dpi_riga, sizeof(dpi_riga),
                     "DPI: no awareness accepted (%lu), continuing "
                     "without it: the product stays usable, just blurry as "
                     "before", err);
        }
    }
}

const char *dpi_esito(void)
{
    return dpi_riga;
}

UINT dpi_di_finestra(HWND h)
{
    UINT d = dpi_fn_finestra ? dpi_fn_finestra(h) : 0;

    /* Zero is what GetDpiForWindow returns for an invalid handle. Fall back
     * to the reference instead of propagating it: zero multiplied by every
     * layout constant would yield zero-sized controls, i.e., an empty window
     * -- a symptom that looks like a drawing bug rather than a division. */
    return d ? d : DPI_RIFERIMENTO;
}

UINT dpi_di_sistema(void)
{
    UINT d = dpi_fn_sistema ? dpi_fn_sistema() : 0;

    return d ? d : DPI_RIFERIMENTO;
}

int dpi_scala(int valore, UINT dpi)
{
    if (dpi == 0) {
        dpi = DPI_RIFERIMENTO;
    }
    /* + DPI_RIFERIMENTO / 2 is round-to-nearest, not ornament: at 150%
     * truncation would turn 12 into 17 instead of 18 and 100 into 149 instead
     * of 150, and a pixel lost per control becomes a crooked column. long long
     * is not for avoiding overflow -- valore * dpi stays well inside a 32-bit
     * int even in this product's worst case (8192 * 384, max width at 400%
     * scale) -- it costs nothing and keeps the math independent of int width
     * in case someone reuses it elsewhere with larger numbers. */
    return (int)(((long long)valore * dpi + DPI_RIFERIMENTO / 2) /
                 DPI_RIFERIMENTO);
}

void dpi_applica_scala_guest(Config *c, UINT dpi)
{
    int w, h;

    if (!c->scala_guest) {
        return;
    }
    w = dpi_scala(c->larghezza, dpi);
    h = dpi_scala(c->altezza, dpi);

    /* 8192 is the cap config_carica imposes on width and height, and what
     * winq_tubo_esegui enforces on the resolution command. Reject the WHOLE
     * increase instead of clamping only the overflowing side: clamping one
     * side would change the guest's aspect ratio, and Android would render at
     * a ratio different from the screen -- a worse bug, harder to recognize,
     * than "the key did nothing". */
    if (w > 8192 || h > 8192) {
        registro_riga(REG_GUSCIO, "guest_scale=yes ignored: %dx%d at scale "
                      "%u/96 would be %dx%d, and 8192 is the per-side maximum. "
                      "Staying at %dx%d.", c->larghezza, c->altezza,
                      (unsigned)dpi, w, h, c->larghezza, c->altezza);
        return;
    }
    if (w == c->larghezza && h == c->altezza) {
        return;   /* unscaled screen: nothing to log */
    }
    registro_riga(REG_GUSCIO, "guest_scale=yes: the guest will render %dx%d instead "
                  "of %dx%d (scale %u/96). The cost is MEASURED (see "
                  "the key's own comment), and the "
                  "density Android derives from the EDID stays the one of "
                  "the old resolution until the density key corrects it "
                  "(see VM_PRONTO in main.c).",
                  w, h, c->larghezza, c->altezza, (unsigned)dpi);
    c->larghezza = w;
    c->altezza = h;
}

void dpi_ruota(int w, int h, bool verso_orizzontale, int *bw, int *bh)
{
    int lungo;
    int corto;

    if (!bw || !bh) {
        return;
    }
    *bw = 0;
    *bh = 0;
    if (w <= 0 || h <= 0) {
        /* Do not send an absurd resolution: QEMU would reject it, or -- worse
         * -- accept it. */
        return;
    }
    lungo = w > h ? w : h;
    corto = w > h ? h : w;
    /* THE TARGET DEPENDS ONLY ON ORIENTATION, not on how it is currently
     * turned: that is the difference between this function and the previous
     * swap. A square screen gives the same target in both orientations, which
     * is not an error. */
    *bw = verso_orizzontale ? lungo : corto;
    *bh = verso_orizzontale ? corto : lungo;
}
