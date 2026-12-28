/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-dpi.c -- tests for the PURE parts of dpi.c only.
 *
 * What is NOT tested here, explicitly: SetProcessDpiAwarenessContext and
 * GetDpiForWindow cannot be tested in a console program, because the former
 * takes effect once per process and the latter needs a real window. They are
 * verified externally with qemu/scripts/verifica-dpi.ps1 on the running product.
 * Here we test the arithmetic, which is the part that can go wrong silently.
 *
 * Counter instead of assert(): with assert() the first failure aborts the
 * program and you do not learn which other cases would have passed. Same
 * pattern as test-log.c and qemu/ui-winq/test-winq-coord.c. */
#include <stdio.h>
#include "shell.h"

static int totali = 0;
static int fallimenti = 0;

#define CHECK(expr) do { \
    totali++; \
    if (!(expr)) { \
        fallimenti++; \
        printf("FALLITO %s:%d  %s\n", __FILE__, __LINE__, #expr); \
    } \
} while (0)

static void a_96_dpi_la_scala_non_cambia_niente(void)
{
    /* 96 is the Win32 reference DPI: at that density one logical pixel IS one
     * physical pixel, so every layout constant must come out unchanged. If
     * this test fails, every window on an unscaled screen shifts -- the most
     * visible failure possible. */
    CHECK(dpi_scala(100, 96) == 100);
    CHECK(dpi_scala(1, 96) == 1);
    CHECK(dpi_scala(0, 96) == 0);
}

static void a_192_dpi_tutto_raddoppia(void)
{
    /* 192 is the density measured on this machine (200% scaling). */
    CHECK(dpi_scala(96, 192) == 192);
    CHECK(dpi_scala(28, 192) == 56);
    CHECK(dpi_scala(100, 192) == 200);
}

static void le_scale_non_intere_arrotondano_al_piu_vicino(void)
{
    /* 144 is 150%, the most common scale after 100 and 200, and the one that
     * catches truncation: 28 * 1.5 is an exact 42, while 12 * 1.5 is 18 and
     * 100 * 1.5 is 150 -- wrong rounding would yield 17 and 149, and one lost
     * pixel per control turns into a crooked column. */
    CHECK(dpi_scala(28, 144) == 42);
    CHECK(dpi_scala(12, 144) == 18);
    CHECK(dpi_scala(100, 144) == 150);
}

static void un_dpi_impossibile_non_azzera_il_layout(void)
{
    /* GetDpiForWindow returns 0 when the handle is invalid, and on a Windows
     * version where the function does not exist dpi_di_finestra returns 96 on
     * its own. If a 96 were missing and a 0 reached here, without this guard
     * every control would end up ZERO-sized: an empty window that looks like a
     * rendering bug rather than a division issue. */
    CHECK(dpi_scala(100, 0) == 100);
}

static void spenta_la_scala_guest_non_tocca_la_risoluzione(void)
{
    Config c;

    config_default(&c);
    dpi_applica_scala_guest(&c, 192);
    CHECK(c.larghezza == 1280);
    CHECK(c.altezza == 800);
}

static void accesa_la_scala_guest_moltiplica_per_la_scala(void)
{
    Config c;

    config_default(&c);
    c.scala_guest = true;
    dpi_applica_scala_guest(&c, 192);
    CHECK(c.larghezza == 2560);
    CHECK(c.altezza == 1600);

    /* At 96 DPI there is nothing to multiply: enabling the key on an unscaled
     * screen must be a no-op, not a doubling out of habit. */
    config_default(&c);
    c.scala_guest = true;
    dpi_applica_scala_guest(&c, 96);
    CHECK(c.larghezza == 1280);
    CHECK(c.altezza == 800);

    config_default(&c);
    c.scala_guest = true;
    dpi_applica_scala_guest(&c, 144);
    CHECK(c.larghezza == 1920);
    CHECK(c.altezza == 1200);

    /* THE EXACT BOUNDARY, not a middle value: 4096 at 192 DPI is 8192, which
     * is the maximum config_carica accepts and virtio-gpu handles. It must
     * pass. This is the lesson this project learned with porta_adb=5555, a
     * middle value that would have passed even with an off-by-one boundary. */
    config_default(&c);
    c.scala_guest = true;
    c.larghezza = 4096;
    c.altezza = 2048;
    dpi_applica_scala_guest(&c, 192);
    CHECK(c.larghezza == 8192);
    CHECK(c.altezza == 4096);
}

static void oltre_il_tetto_la_scala_guest_si_rifiuta_intera(void)
{
    Config c;

    /* REJECTED AS A WHOLE, not clamped to 8192: clamping would change the
     * guest ASPECT RATIO -- 8192x1600 instead of 16000x1600 -- and Android
     * would render at a ratio that does not match the screen, a worse and
     * harder-to-diagnose failure than "the key did nothing, and the log says
     * why". */
    config_default(&c);
    c.scala_guest = true;
    c.larghezza = 8000;
    dpi_applica_scala_guest(&c, 192);
    CHECK(c.larghezza == 8000);
    CHECK(c.altezza == 800);
}

static void il_framebuffer_segue_il_VERSO_non_lo_scambio(void)
{
    int bw = 0, bh = 0;

    /* THE BUG THIS TEST CLOSES, measured by reading the product log: the
     * target used to be "swap what wm size reports", and wm size NEVER CHANGES
     * in this QEMU. So three presses produced the same target three times --
     *     rotazione: verso il verticale   (framebuffer 2560x1600 -> 1600x2560)
     *     rotazione: verso il orizzontale (framebuffer 2560x1600 -> 1600x2560)
     * -- while the orientation alternated properly. Result: after the first
     * press the framebuffer stayed portrait forever, and when Android went
     * back to landscape the content ended up scaled inside letterbox bars. */
    dpi_ruota(2560, 1600, false, &bw, &bh);
    CHECK(bw == 1600 && bh == 2560);   /* to portrait: short side is width */
    dpi_ruota(2560, 1600, true, &bw, &bh);
    CHECK(bw == 2560 && bh == 1600);   /* to landscape: long side is width */

    /* AND IT MUST GIVE THE SAME RESULT if the read geometry is ALREADY
     * portrait: the target depends on the orientation, not on how it is
     * currently rotated. Without this case, reverting to swapping would still
     * pass the two checks above. */
    dpi_ruota(1600, 2560, false, &bw, &bh);
    CHECK(bw == 1600 && bh == 2560);
    dpi_ruota(1600, 2560, true, &bw, &bh);
    CHECK(bw == 2560 && bh == 1600);
}

static void una_geometria_assurda_non_produce_un_bersaglio(void)
{
    int bw = 7, bh = 7;

    /* Zero or negative: zero the target instead of sending QEMU a resolution
     * it would reject (or worse, accept). */
    dpi_ruota(0, 1600, false, &bw, &bh);
    CHECK(bw == 0 && bh == 0);
    dpi_ruota(2560, -1, true, &bw, &bh);
    CHECK(bw == 0 && bh == 0);
    /* A square screen has no orientation: the target is the same in both
     * cases, and that is not an error. */
    dpi_ruota(1000, 1000, false, &bw, &bh);
    CHECK(bw == 1000 && bh == 1000);
    dpi_ruota(1000, 1000, true, &bw, &bh);
    CHECK(bw == 1000 && bh == 1000);
    /* Null pointers: write nowhere and do not crash. */
    dpi_ruota(2560, 1600, true, NULL, &bh);
    dpi_ruota(2560, 1600, true, &bw, NULL);
}

int main(void)
{
    a_96_dpi_la_scala_non_cambia_niente();
    a_192_dpi_tutto_raddoppia();
    le_scale_non_intere_arrotondano_al_piu_vicino();
    un_dpi_impossibile_non_azzera_il_layout();
    spenta_la_scala_guest_non_tocca_la_risoluzione();
    accesa_la_scala_guest_moltiplica_per_la_scala();
    oltre_il_tetto_la_scala_guest_si_rifiuta_intera();
    il_framebuffer_segue_il_VERSO_non_lo_scambio();
    una_geometria_assurda_non_produce_un_bersaglio();

    printf("test-dpi: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
