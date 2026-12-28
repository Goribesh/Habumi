/* test-winq-coord.c -- compiles standalone, without QEMU.
 * Verifies the three cases that matter: matching aspect ratios, wider window
 * (vertical bars), taller window (horizontal bars), plus edges.
 *
 * Counter instead of assert(): with assert() the first failure aborts the
 * program and you do not know how many other cases would have passed -- useful
 * right here where a mapping bug does not crash but puts a touch in the wrong
 * spot, so you want to see ALL broken cases in one shot instead of stopping
 * at the first. Moreover assert() disappears silently if someone compiles with
 * -DNDEBUG; CHECK() does not depend on that macro. The values and conditions
 * match the brief; only the form changes. */
#include <stdio.h>
#include "winq-coord.h"

static int totali = 0;
static int fallimenti = 0;

#define CHECK(expr) do { \
    totali++; \
    if (!(expr)) { \
        fallimenti++; \
        fprintf(stderr, "FALLITO %s:%d: %s\n", __FILE__, __LINE__, #expr); \
    } \
} while (0)

/* Floating-point comparison with tolerance: the expected values here are all
 * exact in binary (integers and halves), but comparing doubles with == invites
 * breakage on the first formula change even when the result is right. 1/1000
 * of a pixel is well below anything that matters. */
static int quasi(double a, double b) {
    double d = a - b;
    return (d < 0 ? -d : d) < 0.001;
}

/* winq_guest_rect has its own tests, not just indirectly through
 * winq_win_to_guest, for a specific reason: winq-present.c calls it DIRECTLY
 * to build the GL viewport. If it were only covered indirectly, a bug in the
 * rectangle (e.g. bars computed on one side only) would pass the touch tests
 * -- which only check the inside/outside verdict -- and would only show up as
 * a shifted image in the window, i.e. looking like a "GL problem". */
static void rettangolo_utile(void) {
    double x, y, w, h;

    /* Matching aspect ratios: no bars, the guest fills the window. */
    WinqGeom uguali = { .win_w = 1280, .win_h = 800, .guest_w = 1280, .guest_h = 800 };
    CHECK(winq_guest_rect(&uguali, &x, &y, &w, &h)
          && quasi(x, 0) && quasi(y, 0) && quasi(w, 1280) && quasi(h, 800));

    /* Wider window: SYMMETRIC 160 px vertical bars. This symmetry is what
     * lets winq-present.c pass the same y to glViewport (bottom origin) and
     * to the window (top origin). */
    WinqGeom larga = { .win_w = 1600, .win_h = 800, .guest_w = 1280, .guest_h = 800 };
    CHECK(winq_guest_rect(&larga, &x, &y, &w, &h)
          && quasi(x, 160) && quasi(y, 0) && quasi(w, 1280) && quasi(h, 800));
    CHECK(quasi(x, larga.win_w - (x + w)));      /* left bar == right bar */

    /* Taller window: symmetric 100 px horizontal bars. */
    WinqGeom alta = { .win_w = 1280, .win_h = 1000, .guest_w = 1280, .guest_h = 800 };
    CHECK(winq_guest_rect(&alta, &x, &y, &w, &h)
          && quasi(x, 0) && quasi(y, 100) && quasi(w, 1280) && quasi(h, 800));
    CHECK(quasi(y, alta.win_h - (y + h)));       /* top bar == bottom bar */

    /* Scaled down to half: scale 0.5, no bars. */
    WinqGeom meta = { .win_w = 640, .win_h = 400, .guest_w = 1280, .guest_h = 800 };
    CHECK(winq_guest_rect(&meta, &x, &y, &w, &h)
          && quasi(x, 0) && quasi(y, 0) && quasi(w, 640) && quasi(h, 400));

    /* Degenerate cases: false and outputs untouched. Matters because
     * winq-present.c decides on this whether it has a usable rectangle or must
     * fall back to the full window. */
    double sentinella = -12345;
    x = y = w = h = sentinella;
    WinqGeom minimizzata = { 0, 0, 1280, 800, 0 };
    CHECK(!winq_guest_rect(&minimizzata, &x, &y, &w, &h));
    CHECK(quasi(x, sentinella) && quasi(y, sentinella)
          && quasi(w, sentinella) && quasi(h, sentinella));
    WinqGeom senza_guest = { 1280, 800, 0, 0, 0 };
    CHECK(!winq_guest_rect(&senza_guest, &x, &y, &w, &h));
}

/* The invariant tying the two callers together: the corner of the rectangle
 * that presentation draws must be the same point that touch maps to guest
 * (0,0), and one pixel earlier must land in the bar. If someone ever changes
 * one of the two functions without the other, this test is what breaks --
 * rather than rendering silently diverging. */
static void disegno_e_tocco_concordano(void) {
    WinqGeom g = { .win_w = 1600, .win_h = 1000, .guest_w = 1280, .guest_h = 800 };
    double x, y, w, h;
    int gx, gy;

    CHECK(winq_guest_rect(&g, &x, &y, &w, &h));
    CHECK(winq_win_to_guest(&g, (int)x, (int)y, &gx, &gy) && gx == 0 && gy == 0);
    CHECK(!winq_win_to_guest(&g, (int)x - 1, (int)y, &gx, &gy));
    CHECK(winq_win_to_guest(&g, (int)(x + w) - 1, (int)(y + h) - 1, &gx, &gy));
    CHECK(!winq_win_to_guest(&g, (int)(x + w), (int)(y + h), &gx, &gy));
}

static void proporzioni_identiche(void) {
    WinqGeom g = { .win_w = 1280, .win_h = 800, .guest_w = 1280, .guest_h = 800 };
    int x, y;
    CHECK(winq_win_to_guest(&g, 0, 0, &x, &y) && x == 0 && y == 0);
    CHECK(winq_win_to_guest(&g, 640, 400, &x, &y) && x == 640 && y == 400);
    CHECK(winq_win_to_guest(&g, 1279, 799, &x, &y) && x == 1279 && y == 799);
}

static void finestra_piu_larga(void) {
    /* 1600x800 for a 1280x800 guest: scale 1.0, 160 px bars on each side. */
    WinqGeom g = { .win_w = 1600, .win_h = 800, .guest_w = 1280, .guest_h = 800 };
    int x, y;
    CHECK(!winq_win_to_guest(&g, 10, 400, &x, &y));      /* left bar */
    CHECK(!winq_win_to_guest(&g, 1590, 400, &x, &y));    /* right bar */
    CHECK(winq_win_to_guest(&g, 160, 0, &x, &y) && x == 0 && y == 0);
    CHECK(winq_win_to_guest(&g, 800, 400, &x, &y) && x == 640 && y == 400);
}

static void finestra_piu_alta(void) {
    /* 1280x1000: scale 1.0, 100 px bars top and bottom. */
    WinqGeom g = { .win_w = 1280, .win_h = 1000, .guest_w = 1280, .guest_h = 800 };
    int x, y;
    CHECK(!winq_win_to_guest(&g, 640, 50, &x, &y));
    CHECK(!winq_win_to_guest(&g, 640, 950, &x, &y));
    CHECK(winq_win_to_guest(&g, 640, 100, &x, &y) && x == 640 && y == 0);
}

static void finestra_ridotta(void) {
    /* Half size: scale 0.5, no bars. */
    WinqGeom g = { .win_w = 640, .win_h = 400, .guest_w = 1280, .guest_h = 800 };
    int x, y;
    CHECK(winq_win_to_guest(&g, 320, 200, &x, &y) && x == 640 && y == 400);
}

static void casi_degeneri(void) {
    WinqGeom zero = { 0, 0, 1280, 800, 0 };
    int x, y;
    CHECK(!winq_win_to_guest(&zero, 0, 0, &x, &y));   /* minimized window */
    WinqGeom senza_guest = { 1280, 800, 0, 0, 0 };
    CHECK(!winq_win_to_guest(&senza_guest, 10, 10, &x, &y));
}

static void rotazioni(void) {
    static const int attesi[4][4][2] = {
        { {0,0}, {3,0}, {0,1}, {3,1} },
        { {0,1}, {0,0}, {3,1}, {3,0} },
        { {3,1}, {0,1}, {3,0}, {0,0} },
        { {3,0}, {3,1}, {0,0}, {0,1} }
    };
    static const int centri[4][2] = { {2,1}, {2,0}, {1,0}, {1,1} };
    for (unsigned r = 0; r < 4; r++) {
        int dw = (r & 1) ? 2 : 4, dh = (r & 1) ? 4 : 2;
        WinqGeom g = { .win_w = dw, .win_h = dh, .guest_w = 4,
                       .guest_h = 2, .rotation = r };
        int gx, gy;
        CHECK(winq_win_to_guest(&g, 0, 0, &gx, &gy)
              && gx == attesi[r][0][0] && gy == attesi[r][0][1]);
        CHECK(winq_win_to_guest(&g, dw - 1, 0, &gx, &gy)
              && gx == attesi[r][1][0] && gy == attesi[r][1][1]);
        CHECK(winq_win_to_guest(&g, 0, dh - 1, &gx, &gy)
              && gx == attesi[r][2][0] && gy == attesi[r][2][1]);
        CHECK(winq_win_to_guest(&g, dw - 1, dh - 1, &gx, &gy)
              && gx == attesi[r][3][0] && gy == attesi[r][3][1]);
        CHECK(winq_win_to_guest(&g, dw / 2, dh / 2, &gx, &gy)
              && gx == centri[r][0] && gy == centri[r][1]);
    }

    /* Raw Android portrait: rotation 3 yields a landscape display. */
    WinqGeom portrait = { .win_w = 2560, .win_h = 1600,
                          .guest_w = 1600, .guest_h = 2560, .rotation = 3 };
    double x, y, w, h;
    int gx = -9, gy = -9;
    CHECK(winq_guest_rect(&portrait, &x, &y, &w, &h)
          && quasi(x, 0) && quasi(y, 0) && quasi(w, 2560) && quasi(h, 1600));
    CHECK(winq_win_to_guest(&portrait, 0, 0, &gx, &gy) && gx == 1599 && gy == 0);

    /* Side bar and out-of-range rotation geometry leave outputs untouched. */
    WinqGeom letterbox = { .win_w = 3000, .win_h = 1600,
                           .guest_w = 1600, .guest_h = 2560, .rotation = 3 };
    gx = gy = -9;
    CHECK(!winq_win_to_guest(&letterbox, 10, 800, &gx, &gy)
          && gx == -9 && gy == -9);
    WinqGeom invalida = { .win_w = 10, .win_h = 10, .guest_w = 4,
                          .guest_h = 2, .rotation = 4 };
    x = y = w = h = -7;
    CHECK(!winq_guest_rect(&invalida, &x, &y, &w, &h)
          && quasi(x, -7) && quasi(y, -7) && quasi(w, -7) && quasi(h, -7));
    CHECK(!winq_win_to_guest(&invalida, 0, 0, &gx, &gy)
          && gx == -9 && gy == -9);
}

int main(void) {
    proporzioni_identiche();
    finestra_piu_larga();
    finestra_piu_alta();
    finestra_ridotta();
    casi_degeneri();
    rettangolo_utile();
    disegno_e_tocco_concordano();
    rotazioni();

    if (fallimenti > 0) {
        fprintf(stderr, "test-winq-coord: %d/%d falliti\n", fallimenti, totali);
        return 1;
    }
    printf("test-winq-coord: tutti passati (%d/%d)\n", totali, totali);
    return 0;
}
