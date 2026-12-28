/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-winq-keymap.c -- tests for the pure key-map module, without a VM. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "winq-keymap.h"

static int falliti;

#define CHECK(c) do {                                                     \
    if (!(c)) {                                                           \
        printf("FALLITA riga %d: %s\n", __LINE__, #c);                    \
        falliti++;                                                        \
    }                                                                     \
} while (0)

/* Writes a temporary file and returns its name. Always the same name: tests
 * run sequentially with no concurrency. */
static const char *scrivi(const char *contenuto)
{
    static const char *nome = "test-mappa-tmp.txt";
    FILE *f = fopen(nome, "wb");
    if (!f) {
        printf("FALLITA: non riesco a scrivere %s\n", nome);
        falliti++;
        return nome;
    }
    fputs(contenuto, f);
    fclose(f);
    return nome;
}

static void prova_file_valido(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;
    const char *p = scrivi("# commento\n"
                           "\n"
                           "joystick WASD 200 750 120\n"
                           "touch Q 250 700\n"
                           "touch SPAZIO 500 850\n");
    CHECK(mappa_carica(m, p, err, sizeof(err), &riga) == true);
    mappa_distruggi(m);
}

static void prova_solo_commenti(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;
    const char *p = scrivi("# niente\n\n# niente\n");
    CHECK(mappa_carica(m, p, err, sizeof(err), &riga) == true);
    mappa_distruggi(m);
}

/* Every bad case checks the line number TOO: a parser that fails without
 * saying where forces manual searching through a thirty-line file. */
static void prova_caso_cattivo(const char *contenuto, int riga_attesa)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;
    const char *p = scrivi(contenuto);
    CHECK(mappa_carica(m, p, err, sizeof(err), &riga) == false);
    CHECK(riga == riga_attesa);
    CHECK(err[0] != '\0');
    mappa_distruggi(m);
}

static void prova_file_inesistente(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;
    CHECK(mappa_carica(m, "non-esiste-affatto.txt", err, sizeof(err), &riga) == false);
    CHECK(err[0] != '\0');
    mappa_distruggi(m);
}

/* The map used by all translation tests. */
static Mappa *mappa_di_prova(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;
    const char *p = scrivi("joystick WASD 200 750 100\n"
                           "touch Q 250 700\n"
                           "touch E 750 700\n");
    CHECK(mappa_carica(m, p, err, sizeof(err), &riga) == true);
    return m;
}

static void prova_tocco(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];
    int n;

    n = mappa_tasto(m, 'Q', true, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_BEGIN);
    /* Q is the touch at slot 0 in mappa_di_prova: swapping the index with E
     * (slot 1) would move the wrong finger in the guest. */
    CHECK(az[0].id == MAPPA_ID_TOCCO(0));
    CHECK(az[0].x_pm == 250 && az[0].y_pm == 700);

    /* Auto-repeat produces nothing. */
    n = mappa_tasto(m, 'Q', true, true, az, MAPPA_AZIONI_MAX);
    CHECK(n == 0);

    n = mappa_tasto(m, 'Q', false, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_END);
    CHECK(az[0].id == MAPPA_ID_TOCCO(0));

    /* An unmapped key returns zero: caller forwards it to the guest. */
    n = mappa_tasto(m, 'Z', true, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 0);

    mappa_distruggi(m);
}

static void prova_joystick(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];
    int n;

    /* First key: BEGIN at CENTER, then UPDATE to target position. Two actions,
     * because several games accept the stick only if the finger touches down
     * inside its area and then drags. */
    n = mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 2);
    CHECK(az[0].tipo == MAPPA_AZ_BEGIN);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);
    CHECK(az[0].x_pm == 200 && az[0].y_pm == 750);
    CHECK(az[1].tipo == MAPPA_AZ_UPDATE);
    CHECK(az[1].id == MAPPA_ID_JOYSTICK);
    CHECK(az[1].x_pm == 200 && az[1].y_pm == 650);   /* up: y - radius */

    /* Second key: UPDATE only, NEVER a second BEGIN. */
    n = mappa_tasto(m, 'D', true, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_UPDATE);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);
    /* Normalized diagonal: 100 * 707 / 1000 = 71, within +-1 per mille. */
    CHECK(az[0].x_pm >= 200 + 70 && az[0].x_pm <= 200 + 72);
    CHECK(az[0].y_pm >= 750 - 72 && az[0].y_pm <= 750 - 70);

    /* One released while the other stays held: UPDATE, not END. */
    n = mappa_tasto(m, 'W', false, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_UPDATE);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);
    CHECK(az[0].x_pm == 300 && az[0].y_pm == 750);   /* right: x + radius */

    /* Last key released: END. */
    n = mappa_tasto(m, 'D', false, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_END);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);

    mappa_distruggi(m);
}

static void prova_joystick_opposti(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];
    int n;

    mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX);
    /* W+S together: zero direction, finger returns to center and stays down. */
    n = mappa_tasto(m, 'S', true, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_UPDATE);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);
    CHECK(az[0].x_pm == 200 && az[0].y_pm == 750);

    mappa_distruggi(m);
}

/* Finding 1: in the reviewed version, m->joy_premuto[i] was written BEFORE
 * the az_max checks. An insufficient az_max returned zero actions yet left
 * internal state already mutated: on the BEGIN branch the next joystick key
 * saw "someone already pressed" and emitted a spurious second BEGIN; on the END
 * branch the key looked released while joy_giu stayed true, so END never came
 * out again -- stuck finger in the guest, the worst bug described in the
 * finding. The test does not inspect internal state (opaque outside this file):
 * it proves it by showing that a later call with full az_max behaves EXACTLY
 * as if the insufficient-az_max calls had never happened. */
static void prova_joystick_az_max_insufficiente(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];
    int n;

    /* BEGIN branch: needs 2 actions (BEGIN+UPDATE). With 0 or 1, write nothing. */
    n = mappa_tasto(m, 'W', true, false, az, 0);
    CHECK(n == 0);
    n = mappa_tasto(m, 'W', true, false, az, 1);
    CHECK(n == 0);

    /* If either call above had already marked W pressed without completing
     * BEGIN, the joystick would look "already down" here and this call would
     * emit only UPDATE instead of the full BEGIN+UPDATE. */
    n = mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 2);
    CHECK(az[0].tipo == MAPPA_AZ_BEGIN);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);
    CHECK(az[1].tipo == MAPPA_AZ_UPDATE);
    CHECK(az[1].id == MAPPA_ID_JOYSTICK);

    /* END branch, the worst case: the joystick is now truly down. Releasing
     * with az_max 0 must write nothing. If state mutated anyway, joy_giu would
     * turn false without END ever reaching the caller: the finger would stay
     * stuck in the guest, because nobody ever told it to lift. */
    n = mappa_tasto(m, 'W', false, false, az, 0);
    CHECK(n == 0);

    /* The full call must emit a real END. If the zero-sized call had already
     * released W, this would return 0 ("nothing changed") instead of END: that
     * 0 is the exact symptom of the stuck finger. */
    n = mappa_tasto(m, 'W', false, false, az, MAPPA_AZIONI_MAX);
    CHECK(n == 1);
    CHECK(az[0].tipo == MAPPA_AZ_END);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);

    mappa_distruggi(m);
}

static void prova_tasto_e_mio(void)
{
    Mappa *m = mappa_di_prova();

    CHECK(mappa_tasto_e_mio(m, 'W') == true);
    CHECK(mappa_tasto_e_mio(m, 'Q') == true);
    CHECK(mappa_tasto_e_mio(m, 'Z') == false);

    mappa_distruggi(m);
}

/* Finding C1 from the overall review: KEY STUCK IN THE GUEST WHEN THE MAP
 * TURNS ON.
 *
 * Sequence: map off, user holds W (guest receives KEY_W DOWN as a normal key),
 * then the map turns on -- end of learn mode, or choosing a profile from the
 * menu. User releases W.
 *
 * The caller suppresses a key when mappa_tasto produces no actions but
 * mappa_tasto_e_mio says it belongs to the map. This test pins the two answers
 * that rule must distinguish: on a zero-action RELEASE, KEYUP must reach the
 * guest (otherwise the guest keeps W held forever), whereas on a zero-action
 * PRESS -- auto-repeat -- it must be suppressed (otherwise holding W types
 * "wwwww" into the game). */
static void prova_rilascio_dopo_accensione_a_tasto_gia_giu(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];

    /* The map was just loaded: as far as it knows W was never pressed, even
     * though the user has been holding it down. So release has nothing to do... */
    CHECK(mappa_tasto(m, 'W', false, false, az, MAPPA_AZIONI_MAX) == 0);
    /* ...yet W IS a mapped key: this pair of answers is what the caller must
     * NOT read as "suppress", or UP never arrives. */
    CHECK(mappa_tasto_e_mio(m, 'W') == true);

    /* Opposite case, the reason suppression exists: auto-repeat is always a
     * PRESS, where zero actions truly means "mine, nothing to do". */
    CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 2);
    CHECK(mappa_tasto(m, 'W', true, true, az, MAPPA_AZIONI_MAX) == 0);
    CHECK(mappa_tasto_e_mio(m, 'W') == true);

    mappa_distruggi(m);
}

/* Measures the finger displacement IN PIXELS in the four cardinal directions
 * and checks it equals atteso_px in all four.
 *
 * PIXELS ARE THE UNIT WHERE THE BUG SHOWS: in per mille the two axes' numbers
 * differ even when everything is right, so comparing them there does not
 * distinguish a round stick from an ellipse. The +-2 tolerance is rounding from
 * the two consecutive integer conversions, not a fudge factor. */
static void verifica_stick_rotondo(Mappa *m, int larghezza, int altezza,
                                   int cx_pm, int cy_pm, int atteso_px)
{
    MappaAzione az[MAPPA_AZIONI_MAX];
    /* up, left, down, right */
    static const char dir[4] = { 'W', 'A', 'S', 'D' };
    int cx_px = mappa_pm_a_px(cx_pm, larghezza);
    int cy_px = mappa_pm_a_px(cy_pm, altezza);
    int i;

    for (i = 0; i < 4; i++) {
        int x_px, y_px, scarto;
        int n = mappa_tasto(m, dir[i], true, false, az, MAPPA_AZIONI_MAX);

        CHECK(n == 2);                       /* BEGIN at center, then UPDATE */
        x_px = mappa_pm_a_px(az[1].x_pm, larghezza);
        y_px = mappa_pm_a_px(az[1].y_pm, altezza);
        /* A cardinal direction moves only one axis: displacement is the sum of
         * both magnitudes, with the other equal to zero. */
        scarto = (x_px > cx_px ? x_px - cx_px : cx_px - x_px)
               + (y_px > cy_px ? y_px - cy_px : cy_px - y_px);
        CHECK(scarto >= atteso_px - 2 && scarto <= atteso_px + 2);
        mappa_tasto(m, dir[i], false, false, az, MAPPA_AZIONI_MAX);
    }
}

/* Finding I1: THE STICK WAS AN ELLIPSE.
 *
 * Radius is in per mille of the SHORT SIDE (spec section 4) specifically so
 * displacement in PIXELS matches in all four directions. Without
 * mappa_imposta_proporzioni, the module added the radius verbatim to both cx
 * (per mille of width) and cy (per mille of height): on 1600x900 with radius
 * 200, "right" moved 320 px and "up" moved 180. */
static void prova_joystick_rotondo_su_area_non_quadrata(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("joystick WASD 500 500 200\n"),
                       err, sizeof(err), &riga) == true);
    mappa_imposta_proporzioni(m, 1600, 900);

    /* 200 per mille of the short side (900 px) is 180 px. */
    verifica_stick_rotondo(m, 1600, 900, 500, 500, 180);

    mappa_distruggi(m);
}

/* Finding N4a: ASPECT DIMENSIONS MUST SURVIVE mappa_carica.
 *
 * mappa_carica zeroes the struct, and dimensions do not come from the file:
 * saving and restoring them is the only reason PICKING A PROFILE FROM THE MENU
 * does not reopen the ellipse until the next resize -- a bug appearing and
 * vanishing for no apparent reason. No test checked it, because all others set
 * dimensions AFTER loading: deleting those lines still passed the suite.
 *
 * Here dimensions are set ONCE, BEFORE, and never touched again. Both places
 * where mappa_carica saves and restores them are covered: successful load and
 * the error branch. */
static void prova_proporzioni_sopravvivono_al_caricamento(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;

    mappa_imposta_proporzioni(m, 1600, 900);

    CHECK(mappa_carica(m, scrivi("joystick WASD 500 500 200\n"),
                       err, sizeof(err), &riga) == true);
    verifica_stick_rotondo(m, 1600, 900, 500, 500, 180);

    /* A FAILED load also zeroes the struct, and dimensions must be restored
     * there too: losing them would make the profile loaded right after
     * elliptical, with nobody connecting the two events. */
    CHECK(mappa_carica(m, scrivi("touch NONESISTE 1 1\n"),
                       err, sizeof(err), &riga) == false);
    CHECK(mappa_carica(m, scrivi("joystick WASD 500 500 200\n"),
                       err, sizeof(err), &riga) == true);
    verifica_stick_rotondo(m, 1600, 900, 500, 500, 180);

    mappa_distruggi(m);
}

/* Finding N3, a REGRESSION: the circle is validated PER AXIS.
 *
 * The check compared the radius -- per mille of the SHORT SIDE -- against cx
 * and cy, which are per mille of their respective axes. On 1600x900
 * "joystick WASD 150 500 200" was REJECTED as extending outside the area, yet
 * pressing A puts the finger at 150 - 113 = 37 per mille, well inside: a valid
 * hand-written profile stopped loading ENTIRELY, and the message was untrue. */
static void prova_joystick_stretto_valido_su_area_non_quadrata(void)
{
    Mappa *m = mappa_crea(), *quadrata = mappa_crea(), *fuori = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    mappa_imposta_proporzioni(m, 1600, 900);
    CHECK(mappa_carica(m, scrivi("joystick WASD 150 500 200\n"),
                       err, sizeof(err), &riga) == true);
    /* And the finger really fits: 200 per mille of the short side (900) is 113
     * per mille of 1600, so "left" puts it at 37 rather than -50. */
    CHECK(mappa_tasto(m, 'A', true, false, az, MAPPA_AZIONI_MAX) == 2);
    CHECK(az[1].x_pm >= 36 && az[1].x_pm <= 38);
    CHECK(az[1].y_pm == 500);

    /* THE SAME FILE on a SQUARE area (dimensions never set) stays rejected,
     * rightly: there 150 - 200 really would be -50. This pair proves validation
     * INSPECTS dimensions: a check ignoring them would give the same answer to
     * both. */
    CHECK(mappa_carica(quadrata, scrivi("joystick WASD 150 500 200\n"),
                       err, sizeof(err), &riga) == false);
    CHECK(riga == 1);

    /* And on the same non-square area we reject what ACTUALLY goes outside:
     * here the short side is height, so on the y axis the radius is a full 200
     * per mille and 100 - 200 is outside. Without this half, a validator that
     * accepted everything would pass the test above. */
    mappa_imposta_proporzioni(fuori, 1600, 900);
    CHECK(mappa_carica(fuori, scrivi("joystick WASD 500 100 200\n"),
                       err, sizeof(err), &riga) == false);
    CHECK(riga == 1);
    CHECK(strstr(err, "outside the area") != NULL);

    mappa_distruggi(m);
    mappa_distruggi(quadrata);
    mappa_distruggi(fuori);
}

/* Findings N1 and N4b: RADIUS CLAMPING WAS NEITHER TESTED NOR REPORTED.
 *
 * No test triggered raggio_dentro_area. The common case is subtle: a game's
 * stick sits in a CORNER where the allowed max is small, so the stick works
 * yet "pulls" a different distance than just traced with the mouse, with
 * nothing explaining it. */
static void prova_impara_raggio_ridotto(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1, misurato = -1, usato = -1;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));

    /* Dimensions unset: square area. Center 100 from the left edge, clicked
     * edge 300 away: allowed max is 100. */
    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == true);
    /* Before a learn session completes there is nothing to report: returning a
     * stale number as new would log "radius reduced" on a gesture that reduced
     * nothing. */
    CHECK(mappa_impara_raggio(m, &misurato, &usato) == false);
    CHECK(mappa_impara_punto(m, 100, 500) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, 400, 500) == MAPPA_ESITO_FATTO);

    CHECK(mappa_impara_raggio(m, &misurato, &usato) == true);
    CHECK(misurato == 300);
    CHECK(usato == 100);

    /* And the CLAMPED radius is what landed in the map: A takes the finger to
     * exactly zero, not outside. */
    CHECK(mappa_tasto(m, 'A', true, false, az, MAPPA_AZIONI_MAX) == 2);
    CHECK(az[1].x_pm == 0 && az[1].y_pm == 500);
    mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

    /* Why clamping exists: what is written can be read back. */
    CHECK(mappa_salva(m, "test-mappa-ridotta.txt", err, sizeof(err)) == true);
    CHECK(mappa_carica(m2, "test-mappa-ridotta.txt", err, sizeof(err), &riga)
          == true);
    remove("test-mappa-ridotta.txt");

    /* A gesture that does NOT exceed the area must not look clamped, or the
     * caller would log that line on every learn session and it would stop
     * being informative. */
    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == true);
    CHECK(mappa_impara_punto(m, 500, 500) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, 600, 500) == MAPPA_ESITO_FATTO);
    CHECK(mappa_impara_raggio(m, &misurato, &usato) == true);
    CHECK(misurato == 100 && usato == 100);

    mappa_distruggi(m);
    mappa_distruggi(m2);
}

/* Clamping is computed PER AXIS, like reader validation.
 *
 * On 1600x900 a margin of 100 per mille of WIDTH is 178 per mille of the short
 * side, not 100: a max computed without converting would clamp to 100, making
 * the stick nearly half as large as it could be -- silently small, the same
 * bug as finding N1 with a different number. */
static void prova_impara_raggio_ridotto_per_asse(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1, misurato = -1, usato = -1;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));
    mappa_imposta_proporzioni(m, 1600, 900);
    mappa_imposta_proporzioni(m2, 1600, 900);

    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == true);
    CHECK(mappa_impara_punto(m, 100, 500) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, 400, 500) == MAPPA_ESITO_FATTO);
    CHECK(mappa_impara_raggio(m, &misurato, &usato) == true);
    CHECK(misurato == 533);   /* 300 per mille of 1600 px, in per mille of 900 */
    CHECK(usato == 178);      /* 100 per mille of 1600 px, same */

    /* The finger lands right on the area edge, neither short nor past it. */
    CHECK(mappa_tasto(m, 'A', true, false, az, MAPPA_AZIONI_MAX) == 2);
    CHECK(az[1].x_pm == 0);
    mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

    /* And the written file reloads WITH THE SAME DIMENSIONS: that is where a
     * radius one per mille too big would be rejected by the reader. */
    CHECK(mappa_salva(m, "test-mappa-ridotta-asse.txt", err, sizeof(err))
          == true);
    CHECK(mappa_carica(m2, "test-mappa-ridotta-asse.txt", err, sizeof(err),
                       &riga) == true);
    remove("test-mappa-ridotta-asse.txt");

    mappa_distruggi(m);
    mappa_distruggi(m2);
}

/* Finding N1: ZERO RADIUS IS NOT WRITTEN.
 *
 * With center at (0,500) -- stick drawn flush against the left edge -- the
 * allowed max is zero, and the module used to write "joystick WASD 0 500 0": a
 * file that reloads without error and a DEAD stick, with BEGIN and UPDATE at
 * the same point, no direction, and no log line saying so. */
static void prova_impara_raggio_zero_rifiutato(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1, misurato = -1, usato = -1;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));

    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == true);
    CHECK(mappa_impara_punto(m, 0, 500) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, 200, 500) == MAPPA_ESITO_FALLITO);
    /* Caller can explain WHY: the gesture measured 200 and nothing remained. */
    CHECK(mappa_impara_raggio(m, &misurato, &usato) == true);
    CHECK(misurato == 200 && usato == 0);
    /* And NOTHING was written. A dead stick would have stolen W, A, S, D from
     * the guest while giving nothing in return. */
    CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 0);
    CHECK(mappa_tasto_e_mio(m, 'W') == false);
    /* Learn mode is CLOSED, as for every MAPPA_ESITO_FALLITO: the next click
     * finds nothing active. */
    CHECK(mappa_impara_punto(m, 500, 500) == MAPPA_ESITO_FALLITO);

    /* Same rejection when both clicks hit the same point: measured radius is
     * zero and the stick would be just as dead. */
    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == true);
    CHECK(mappa_impara_punto(m, 500, 500) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, 500, 500) == MAPPA_ESITO_FALLITO);
    CHECK(mappa_impara_raggio(m, &misurato, &usato) == true);
    CHECK(misurato == 0 && usato == 0);
    CHECK(mappa_tasto_e_mio(m, 'W') == false);

    mappa_distruggi(m);
}

/* Finding N4c: DIMENSIONS NEVER SET, OR ZERO.
 *
 * That covers a freshly created module and a minimized window. The contract
 * (winq-keymap.h) says it then behaves like a SQUARE area -- radius added
 * verbatim -- and above all does not divide by zero: per-axis conversions put
 * the short side in the denominator, and no test pinned this case. */
static void prova_proporzioni_non_impostate_o_a_zero(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1, misurato = -1, usato = -1, k;

    for (k = 0; k < 4; k++) {
        /* k == 0: never set. Then the three empty-area forms, each after REAL
         * dimensions: returning to zero must CLEAR them instead of leaving
         * the last good values active (see mappa_imposta_proporzioni). */
        if (k > 0) mappa_imposta_proporzioni(m, 1600, 900);
        if (k == 1) mappa_imposta_proporzioni(m, 0, 0);
        if (k == 2) mappa_imposta_proporzioni(m, 1600, 0);
        if (k == 3) mappa_imposta_proporzioni(m, 0, 900);

        CHECK(mappa_carica(m, scrivi("joystick WASD 500 500 200\n"),
                           err, sizeof(err), &riga) == true);
        /* SQUARE behavior: radius is added verbatim to both axes, in per
         * mille, with no conversions and no divisions. */
        CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 2);
        CHECK(az[1].x_pm == 500 && az[1].y_pm == 300);
        mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);
        CHECK(mappa_tasto(m, 'D', true, false, az, MAPPA_AZIONI_MAX) == 2);
        CHECK(az[1].x_pm == 700 && az[1].y_pm == 500);
        mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

        /* And learn mode measures in per mille without dividing by zero. */
        CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == true);
        CHECK(mappa_impara_punto(m, 400, 500) == MAPPA_ESITO_ANCORA);
        CHECK(mappa_impara_punto(m, 400, 350) == MAPPA_ESITO_FATTO);
        CHECK(mappa_impara_raggio(m, &misurato, &usato) == true);
        CHECK(misurato == 150 && usato == 150);
    }

    mappa_distruggi(m);
}

/* Same defect in reverse: learn mode measured the radius by summing
 * width-per-mille and height-per-mille, so the same visual gesture produced
 * nearly double the radius depending on direction -- 113 to the right versus
 * 200 upward, over the same pixel distance. */
static void prova_impara_raggio_uguale_in_ogni_direzione(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    char err[128];
    int riga = -1;
    const int larghezza = 1600, altezza = 900, raggio_px = 180;
    const int cx_px = 800, cy_px = 450;
    MappaAzione az[MAPPA_AZIONI_MAX];
    int r_destra, r_sopra;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));
    CHECK(mappa_carica(m2, scrivi("# vuota\n"), err, sizeof(err), &riga));
    mappa_imposta_proporzioni(m, larghezza, altezza);
    mappa_imposta_proporzioni(m2, larghezza, altezza);

    /* Center, then an edge point 180 px RIGHT. */
    mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK);
    CHECK(mappa_impara_punto(m, mappa_px_a_pm(cx_px, larghezza),
                             mappa_px_a_pm(cy_px, altezza))
          == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, mappa_px_a_pm(cx_px + raggio_px, larghezza),
                             mappa_px_a_pm(cy_px, altezza))
          == MAPPA_ESITO_FATTO);

    /* Center, then an edge point 180 px UP: same pixel distance. */
    mappa_impara_inizia(m2, MAPPA_IMPARA_JOYSTICK);
    CHECK(mappa_impara_punto(m2, mappa_px_a_pm(cx_px, larghezza),
                             mappa_px_a_pm(cy_px, altezza))
          == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m2, mappa_px_a_pm(cx_px, larghezza),
                             mappa_px_a_pm(cy_px - raggio_px, altezza))
          == MAPPA_ESITO_FATTO);

    /* Radius is not directly observable (struct is opaque): read it from the
     * vertical displacement produced by W, which is in per mille of height in
     * both maps and therefore comparable. */
    CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 2);
    r_destra = 500 - az[1].y_pm;
    CHECK(mappa_tasto(m2, 'W', true, false, az, MAPPA_AZIONI_MAX) == 2);
    r_sopra = 500 - az[1].y_pm;

    CHECK(r_destra >= r_sopra - 2 && r_destra <= r_sopra + 2);
    /* And the right value: 180 px on a height of 900 is 200 per mille. */
    CHECK(r_sopra >= 198 && r_sopra <= 202);

    mappa_distruggi(m);
    mappa_distruggi(m2);
}

/* Finding I6: the spec (section 13) requires pixel->permille->pixel to return
 * within one pixel, and nobody had tested it -- it was false because both
 * conversions truncated: on 2880 px, 2879 became 999 per mille and returned
 * 2877. Both directions now round, tested here on every pixel of several real
 * widths. */
static void prova_giro_pixel_permille_pixel(void)
{
    static const int lati[] = { 1, 2, 3, 720, 900, 1600, 2880 };
    size_t k;

    for (k = 0; k < sizeof(lati) / sizeof(lati[0]); k++) {
        int lato = lati[k], px, peggiore = 0;

        for (px = 0; px < lato; px++) {
            int pm = mappa_px_a_pm(px, lato);
            int ritorno = mappa_pm_a_px(pm, lato);
            int scarto = ritorno > px ? ritorno - px : px - ritorno;

            if (scarto > peggiore) peggiore = scarto;
            /* Outside 0..1000 per mille would not even be writable to the
             * file: the round trip must stay within the format. */
            CHECK(pm >= 0 && pm <= 1000);
        }
        CHECK(peggiore <= 1);
    }

    /* Clamping (finding I3b): 1000 per mille is legal and must denote the LAST
     * pixel. Without it, "touch SPAZIO 500 1000" produced a pixel OUTSIDE the
     * client area and the touch was rejected downstream -- never firing,
     * silently. */
    CHECK(mappa_pm_a_px(1000, 1600) == 1599);
    CHECK(mappa_pm_a_px(1000, 900) == 899);
    CHECK(mappa_pm_a_px(0, 1600) == 0);
    /* Empty client area (minimized window): zero, not division by zero. */
    CHECK(mappa_pm_a_px(500, 0) == 0);
    CHECK(mappa_px_a_pm(100, 0) == 0);
}

static void prova_rilascia_tutto(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];
    int n;

    mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX);
    mappa_tasto(m, 'Q', true, false, az, MAPPA_AZIONI_MAX);
    mappa_tasto(m, 'E', true, false, az, MAPPA_AZIONI_MAX);

    n = mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);
    CHECK(n == 3);
    CHECK(az[0].tipo == MAPPA_AZ_END);
    CHECK(az[0].id == MAPPA_ID_JOYSTICK);
    CHECK(az[1].tipo == MAPPA_AZ_END);
    CHECK(az[1].id == MAPPA_ID_TOCCO(0));   /* Q, touch at index 0 */
    CHECK(az[2].tipo == MAPPA_AZ_END);
    CHECK(az[2].id == MAPPA_ID_TOCCO(1));   /* E, touch at index 1 */

    /* Called twice in a row, the second call produces nothing. */
    n = mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);
    CHECK(n == 0);

    mappa_distruggi(m);
}

/* The case that sizes MAPPA_AZIONI_MAX: all touches plus the joystick down
 * together, i.e. 33 ENDs in one call.
 *
 * The 32 keys deliberately EXCLUDE W, A, S, D: if they included them, those
 * four would belong to both joystick and touches and the expected count would
 * become ambiguous -- and a test with a fuzzy count assertion does not prove
 * the count. There are 26 - 4 = 22 letters plus 10 digits: exactly 32. */
static const char TASTI_32[] = "BCEFGHIJKLMNOPQRTUVXYZ0123456789";

static void prova_rilascia_tutto_al_massimo(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128], testo[4096];
    int riga = -1, i, n, len = 0;

    CHECK(sizeof(TASTI_32) - 1 == MAPPA_TOCCHI_MAX);

    len += snprintf(testo + len, sizeof(testo) - len, "joystick WASD 500 500 100\n");
    for (i = 0; i < MAPPA_TOCCHI_MAX; i++) {
        len += snprintf(testo + len, sizeof(testo) - len,
                        "touch %c %d %d\n", TASTI_32[i], 100 + i, 200);
    }
    CHECK(mappa_carica(m, scrivi(testo), err, sizeof(err), &riga) == true);

    mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX);
    for (i = 0; i < MAPPA_TOCCHI_MAX; i++) {
        mappa_tasto(m, TASTI_32[i], true, false, az, MAPPA_AZIONI_MAX);
    }
    n = mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);
    CHECK(n == MAPPA_TOCCHI_MAX + 1);   /* 33: no truncation */

    /* The caller uses az[].id to assign multi-touch slots in the guest: two
     * fingers with the same ID would step on each other in the same slot.
     * Here is the worst case, 33 IDs at once, the right place to catch a
     * collision. */
    {
        bool tutti_diversi = true;
        int j;
        for (i = 0; i < n && tutti_diversi; i++) {
            for (j = i + 1; j < n; j++) {
                if (az[i].id == az[j].id) { tutti_diversi = false; break; }
            }
        }
        CHECK(tutti_diversi);
    }

    mappa_distruggi(m);
}

static void prova_caricamento_fallito_svuota(void)
{
    Mappa *m = mappa_di_prova();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    CHECK(mappa_tasto(m, 'Q', true, false, az, MAPPA_AZIONI_MAX) == 1);
    mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

    CHECK(mappa_carica(m, scrivi("touch NONESISTE 1 1\n"),
                       err, sizeof(err), &riga) == false);
    /* Q was in the PREVIOUS map: after failure it must no longer exist. */
    CHECK(mappa_tasto(m, 'Q', true, false, az, MAPPA_AZIONI_MAX) == 0);

    mappa_distruggi(m);
}

static void prova_impara_tocco(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("touch Q 250 700\n"), err, sizeof(err), &riga));

    /* A new key is added. */
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, 'R') == true);
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_FATTO);
    CHECK(mappa_tasto(m, 'R', true, false, az, MAPPA_AZIONI_MAX) == 1);
    CHECK(az[0].x_pm == 400 && az[0].y_pm == 300);
    mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

    /* An already-assigned key is REPLACED. */
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, 'Q') == true);
    CHECK(mappa_impara_punto(m, 111, 222) == MAPPA_ESITO_FATTO);
    CHECK(mappa_tasto(m, 'Q', true, false, az, MAPPA_AZIONI_MAX) == 1);
    CHECK(az[0].x_pm == 111 && az[0].y_pm == 222);

    mappa_distruggi(m);
}

/* Finding I5: mappa_impara_punto returned false WITH TWO MEANINGS, and the
 * caller could not tell them apart. At max touches the module closed learn
 * mode and returned false; the caller read "incomplete" and kept its flag set,
 * the two states diverged, and every subsequent click vanished without a log
 * line. Here BOTH branches that used to share one value are tested. */
static void prova_impara_punto_ancora_e_fallito(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128], testo[4096];
    int riga = -1, i, len = 0;

    CHECK(mappa_carica(m, scrivi("touch Q 250 700\n"), err, sizeof(err), &riga));

    /* ANCORA: the click arrived before the key. Learn mode stays OPEN, and
     * indeed the key can still be supplied and the assignment completes. */
    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO) == true);
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_tasto(m, 'R') == true);
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_FATTO);
    CHECK(mappa_tasto(m, 'R', true, false, az, MAPPA_AZIONI_MAX) == 1);
    mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

    /* FALLITO: map full. Learn mode CLOSES on its own without writing
     * anything, and the caller must be able to tell. */
    for (i = 0; i < MAPPA_TOCCHI_MAX; i++) {
        len += snprintf(testo + len, sizeof(testo) - len,
                        "touch %c %d %d\n", TASTI_32[i], 100 + i, 200);
    }
    CHECK(mappa_carica(m, scrivi(testo), err, sizeof(err), &riga) == true);

    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO) == true);
    CHECK(mappa_impara_tasto(m, 'W') == true);   /* W is not among the 32 */
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_FALLITO);
    /* Learn mode is truly closed: a second click finds nothing active (before
     * it stayed open only in the caller's head), and no key can be given
     * either. */
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_FALLITO);
    CHECK(mappa_impara_tasto(m, 'W') == false);
    /* And nothing was written: W remains unmapped. */
    CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 0);

    mappa_distruggi(m);
}

/* Finding I2: mappa_salva wiped user comments. The shipped profile,
 * runtime/keymaps/default.txt, has six comment lines documenting the format:
 * the first "learn a key" made them disappear. */
static void prova_salva_conserva_commenti_in_testa(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    char err[128], riletto[2048];
    int riga = -1;
    size_t letti;
    FILE *f;
    static const char *nome = "test-mappa-commenti.txt";

    f = fopen(nome, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs("# prima riga: il formato\n"
          "# seconda riga: annotazione dell'utente\n"
          "\n"
          "# terza, dopo una riga vuota\n"
          "touch Q 250 700\n"
          "# questo sta IN MEZZO e non si conserva (limite dichiarato)\n"
          "touch E 750 700\n", f);
    fclose(f);

    CHECK(mappa_carica(m, nome, err, sizeof(err), &riga) == true);
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, 'R') == true);
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_FATTO);
    CHECK(mappa_salva(m, nome, err, sizeof(err)) == true);

    f = fopen(nome, "rb");
    CHECK(f != NULL);
    if (!f) return;
    letti = fread(riletto, 1, sizeof(riletto) - 1, f);
    riletto[letti] = '\0';
    fclose(f);

    CHECK(strstr(riletto, "# prima riga: il formato") != NULL);
    CHECK(strstr(riletto, "# seconda riga: annotazione dell'utente") != NULL);
    CHECK(strstr(riletto, "# terza, dopo una riga vuota") != NULL);
    /* The fixed header is NOT prepended above existing comments: the file
     * would grow by two lines on every save. */
    CHECK(strstr(riletto, "saved by learn mode") == NULL);
    /* And what was written reloads: preserved comments must not break the
     * reader. */
    CHECK(mappa_carica(m2, nome, err, sizeof(err), &riga) == true);

    /* On a file that does NOT exist, write the usual fixed header. */
    remove("test-mappa-senza-testa.txt");
    CHECK(mappa_salva(m, "test-mappa-senza-testa.txt", err, sizeof(err)) == true);
    f = fopen("test-mappa-senza-testa.txt", "rb");
    CHECK(f != NULL);
    if (f) {
        letti = fread(riletto, 1, sizeof(riletto) - 1, f);
        riletto[letti] = '\0';
        fclose(f);
        CHECK(strstr(riletto, "saved by learn mode") != NULL);
    }

    remove("test-mappa-senza-testa.txt");
    remove(nome);
    mappa_distruggi(m);
    mappa_distruggi(m2);
}

/* Finding N5: A COMMENT LINE LONGER THAN THE BUFFER CLOSES THE HEADER.
 *
 * The comment claimed it was preserved whole; instead only the first chunk was
 * kept, with a '\n' slapped on the end, and the rest was lost. The output file
 * contained a line as long as the whole buffer -- the exact line mappa_carica
 * rejects as too long: the same module writing a file it cannot reload. */
static void prova_salva_commento_troppo_lungo(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    char err[128], testo[1024], riletto[2048];
    int riga = -1, i, len = 0;
    size_t letti;
    FILE *f;
    static const char *nome = "test-mappa-commento-lungo.txt";

    len += snprintf(testo + len, sizeof(testo) - len, "# corto e conservato\n#");
    for (i = 0; i < 400; i++) testo[len++] = 'x';
    len += snprintf(testo + len, sizeof(testo) - len, "\ntouch Q 250 700\n");

    f = fopen(nome, "wb");
    CHECK(f != NULL);
    if (!f) { mappa_distruggi(m); mappa_distruggi(m2); return; }
    fwrite(testo, 1, (size_t)len, f);
    fclose(f);

    /* mappa_carica rejects this file, rightly: the line limit applies to
     * comments too. We still reach saving over it because the long line may
     * appear AFTER loading, edited by hand. */
    CHECK(mappa_carica(m, nome, err, sizeof(err), &riga) == false);
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, 'R') == true);
    CHECK(mappa_impara_punto(m, 400, 300) == MAPPA_ESITO_FATTO);
    CHECK(mappa_salva(m, nome, err, sizeof(err)) == true);

    f = fopen(nome, "rb");
    CHECK(f != NULL);
    if (!f) { mappa_distruggi(m); mappa_distruggi(m2); return; }
    letti = fread(riletto, 1, sizeof(riletto) - 1, f);
    riletto[letti] = '\0';
    fclose(f);

    /* The short comment BEFORE it is preserved; the overly long one is not,
     * not even partially. */
    CHECK(strstr(riletto, "# corto e conservato") != NULL);
    CHECK(strstr(riletto, "xxxxxxxx") == NULL);
    /* And what really matters: the rewritten file reloads. Before, it did not. */
    CHECK(mappa_carica(m2, nome, err, sizeof(err), &riga) == true);

    /* The LAST line of a file may legitimately omit '\n', and that is not
     * "too long": such a comment must be PRESERVED. That is the half a check
     * solely for missing '\n' would discard, and happens on a hand-written
     * comment-only file. */
    f = fopen(nome, "wb");
    CHECK(f != NULL);
    if (!f) { mappa_distruggi(m); mappa_distruggi(m2); return; }
    fputs("# senza fine riga finale", f);
    fclose(f);
    CHECK(mappa_salva(m, nome, err, sizeof(err)) == true);
    f = fopen(nome, "rb");
    CHECK(f != NULL);
    if (f) {
        letti = fread(riletto, 1, sizeof(riletto) - 1, f);
        riletto[letti] = '\0';
        fclose(f);
        /* With '\n' added, or the first data line would glue onto it. */
        CHECK(strstr(riletto, "# senza fine riga finale\ntouch R") != NULL);
    }
    CHECK(mappa_carica(m2, nome, err, sizeof(err), &riga) == true);

    remove(nome);
    mappa_distruggi(m);
    mappa_distruggi(m2);
}

/* Line counter: mappa_carica incremented per fgets rather than per real line
 * ending. A physical line longer than the buffer not only drifted line
 * numbers: its TAIL was parsed as a separate line, so a long COMMENT made the
 * file fail with "unrecognized line" -- the most misleading message possible
 * for a line the format allows. */
static void prova_riga_troppo_lunga(void)
{
    Mappa *m = mappa_crea();
    char err[128], testo[1024];
    int riga = -1, i, len = 0;

    len += snprintf(testo + len, sizeof(testo) - len, "touch Q 250 700\n#");
    for (i = 0; i < 400; i++) testo[len++] = 'x';
    len += snprintf(testo + len, sizeof(testo) - len, "\ntouch E 750 700\n");

    CHECK(mappa_carica(m, scrivi(testo), err, sizeof(err), &riga) == false);
    CHECK(riga == 2);
    CHECK(strstr(err, "too long") != NULL);

    /* The LAST line of a file may legitimately omit the trailing '\n':
     * that is not "too long". */
    CHECK(mappa_carica(m, scrivi("touch Q 250 700"), err, sizeof(err), &riga)
          == true);

    mappa_distruggi(m);
}

static void prova_impara_joystick(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));

    mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK);
    /* First click: the center. Does not finish yet. */
    CHECK(mappa_impara_punto(m, 200, 750) == MAPPA_ESITO_ANCORA);
    /* Second click: a point on the edge, 100 per mille away. */
    CHECK(mappa_impara_punto(m, 300, 750) == MAPPA_ESITO_FATTO);

    CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 2);
    CHECK(az[0].x_pm == 200 && az[0].y_pm == 750);
    CHECK(az[1].x_pm == 200 && az[1].y_pm == 650);

    mappa_distruggi(m);
}

static void prova_impara_annulla(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("touch Q 250 700\n"), err, sizeof(err), &riga));
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, 'R') == true);
    CHECK(mappa_impara_annulla(m) == true);
    CHECK(mappa_impara_annulla(m) == false);
    /* R must not have landed in the map. */
    CHECK(mappa_tasto(m, 'R', true, false, az, MAPPA_AZIONI_MAX) == 0);
    /* And Q must remain. */
    CHECK(mappa_tasto(m, 'Q', true, false, az, MAPPA_AZIONI_MAX) == 1);

    mappa_distruggi(m);
}

/* Constraint: must not be able to create a map that mappa_carica rejects. If a
 * joystick is defined, learn mode cannot assign a touch to its four keys: what
 * is written would not be reloadable. */
static void prova_impara_rifiuta_joystick(void)
{
    Mappa *m = mappa_crea();
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("joystick WASD 200 750 100\n"), err, sizeof(err), &riga));

    /* All four joystick keys (W, A, S, D) must be rejected. */
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, 'W') == false);
    CHECK(mappa_impara_tasto(m, 'A') == false);
    CHECK(mappa_impara_tasto(m, 'S') == false);
    CHECK(mappa_impara_tasto(m, 'D') == false);
    /* Other keys are fine. */
    CHECK(mappa_impara_tasto(m, 'Q') == true);

    mappa_distruggi(m);
}

/* Review finding 1: the check also works in reverse. Before the fix,
 * mappa_impara_punto hardcoded the four joystick keys to W/A/S/D without
 * checking m->tocchi, so you could learn a touch on W and then learn the
 * joystick on top: mappa_salva wrote a file mappa_carica immediately rejected.
 * The joystick ALWAYS uses W, A, S, D, so the conflict is already known when
 * entering learn mode, and mappa_impara_inizia must refuse. */
static void prova_impara_rifiuta_joystick_verso_opposto(void)
{
    Mappa *m = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));

    /* Learn a touch on W on an empty map: no joystick exists yet, so accepted. */
    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO) == true);
    CHECK(mappa_impara_tasto(m, 'W') == true);
    CHECK(mappa_impara_punto(m, 250, 700) == MAPPA_ESITO_FATTO);

    /* Now W is a touch: asking to learn the joystick (which would use W as one
     * of its four keys) must fail immediately. */
    CHECK(mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK) == false);

    /* The map must be unchanged after the rejected attempt: the touch on W
     * still works... */
    CHECK(mappa_tasto(m, 'W', true, false, az, MAPPA_AZIONI_MAX) == 1);
    CHECK(az[0].x_pm == 250 && az[0].y_pm == 700);
    mappa_rilascia_tutto(m, az, MAPPA_AZIONI_MAX);

    /* ...and no joystick was defined: A is neither a touch nor part of a
     * joystick, so it must remain unmapped. */
    CHECK(mappa_tasto(m, 'A', true, false, az, MAPPA_AZIONI_MAX) == 0);

    mappa_distruggi(m);
}

/* The test that counts: what learn mode writes, the reader reads back. */
static void prova_salva_e_rileggi(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));
    mappa_impara_inizia(m, MAPPA_IMPARA_JOYSTICK);
    CHECK(mappa_impara_punto(m, 200, 750) == MAPPA_ESITO_ANCORA);
    CHECK(mappa_impara_punto(m, 300, 750) == MAPPA_ESITO_FATTO);
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    mappa_impara_tasto(m, 'Q');
    CHECK(mappa_impara_punto(m, 250, 700) == MAPPA_ESITO_FATTO);

    CHECK(mappa_salva(m, "test-mappa-salvata.txt", err, sizeof(err)) == true);
    CHECK(mappa_carica(m2, "test-mappa-salvata.txt", err, sizeof(err), &riga) == true);
    CHECK(mappa_tasto(m2, 'Q', true, false, az, MAPPA_AZIONI_MAX) == 1);
    CHECK(az[0].x_pm == 250 && az[0].y_pm == 700);
    CHECK(mappa_tasto(m2, 'W', true, false, az, MAPPA_AZIONI_MAX) == 2);

    remove("test-mappa-salvata.txt");
    mappa_distruggi(m);
    mappa_distruggi(m2);
}

/* Review finding 3: prova_salva_e_rileggi only uses 'Q' and the joystick, i.e.
 * keys that write and read themselves. Keys with long names go through
 * vk_a_nome on write and nome_a_vk on read -- a different path, never tested
 * above. 0x20 is the vk of SPACE in tasti[] in winq-keymap.c: if vk_a_nome or
 * nome_a_vk drifted apart on a long name, this test (not just the 'Q' one)
 * would catch it. */
static void prova_salva_e_rileggi_nome_esteso(void)
{
    Mappa *m = mappa_crea(), *m2 = mappa_crea();
    MappaAzione az[MAPPA_AZIONI_MAX];
    char err[128];
    int riga = -1;
    const int vk_spazio = 0x20;

    CHECK(mappa_carica(m, scrivi("# vuota\n"), err, sizeof(err), &riga));
    mappa_impara_inizia(m, MAPPA_IMPARA_TOCCO);
    CHECK(mappa_impara_tasto(m, vk_spazio) == true);
    CHECK(mappa_impara_punto(m, 500, 850) == MAPPA_ESITO_FATTO);

    CHECK(mappa_salva(m, "test-mappa-salvata-nome.txt", err, sizeof(err)) == true);
    {
        FILE *f = fopen("test-mappa-salvata-nome.txt", "rb");
        char testo[512] = {0};
        CHECK(f != NULL);
        if (f) {
            fread(testo, 1, sizeof(testo) - 1, f);
            fclose(f);
            CHECK(strstr(testo, "touch SPACE 500 850") != NULL);
            CHECK(strstr(testo, "SPAZIO") == NULL);
        }
    }
    CHECK(mappa_carica(m2, "test-mappa-salvata-nome.txt", err, sizeof(err), &riga) == true);
    CHECK(mappa_tasto(m2, vk_spazio, true, false, az, MAPPA_AZIONI_MAX) == 1);
    CHECK(az[0].x_pm == 500 && az[0].y_pm == 850);

    remove("test-mappa-salvata-nome.txt");
    mappa_distruggi(m);
    mappa_distruggi(m2);
}

int main(void)
{
    {
        Mappa *m = mappa_crea();
        char err[128];
        int riga;
        CHECK(mappa_carica(m, scrivi("touch SPACE 100 100\n"
                                   "touch ENTER 200 200\n"
                                   "touch SHIFT 300 300\n"
                                   "touch UP 400 400\n"
                                   "touch DOWN 500 500\n"
                                   "touch LEFT 600 600\n"
                                   "touch RIGHT 700 700\n"),
                           err, sizeof(err), &riga));
        mappa_distruggi(m);
    }
    prova_file_valido();
    prova_solo_commenti();
    prova_caso_cattivo("touch NONESISTE 100 100\n", 1);
    prova_caso_cattivo("touch Q -1 100\n", 1);
    prova_caso_cattivo("touch Q 1001 100\n", 1);
    prova_caso_cattivo("touch Q 100\n", 1);
    prova_caso_cattivo("touch Q 100 100 100\n", 1);
    prova_caso_cattivo("touch Q 100 100\ntouch Q 200 200\n", 2);
    prova_caso_cattivo("joystick WASD 1 1 1\njoystick WASD 2 2 2\n", 2);
    prova_caso_cattivo("# commento\nrigaqualsiasi\n", 2);
    /* Finding 2: a key shared between joystick and touch is rejected, in
     * either declaration order in the file. */
    prova_caso_cattivo("joystick WASD 200 750 100\n"
                       "touch W 100 100\n", 2);
    prova_caso_cattivo("touch W 100 100\n"
                       "joystick WASD 200 750 100\n", 2);
    /* Finding M2: all four joystick keys must be distinct, or three of four
     * slots are dead with nothing saying so. */
    prova_caso_cattivo("joystick WWWW 200 750 120\n", 1);
    prova_caso_cattivo("joystick WASW 200 750 120\n", 1);
    /* Finding I3a: all three fields are in range but the CIRCLE extends
     * outside the area, and the exiting direction silently fails. One case for
     * the left edge and one for the bottom: separate checks, so testing only
     * one would let the other slip through. */
    prova_caso_cattivo("joystick WASD 200 750 250\n", 1);
    prova_caso_cattivo("joystick WASD 500 900 150\n", 1);
    prova_file_inesistente();
    prova_joystick_stretto_valido_su_area_non_quadrata();
    prova_proporzioni_sopravvivono_al_caricamento();
    prova_proporzioni_non_impostate_o_a_zero();
    prova_riga_troppo_lunga();
    prova_tocco();
    prova_joystick();
    prova_joystick_opposti();
    prova_joystick_rotondo_su_area_non_quadrata();
    prova_joystick_az_max_insufficiente();
    prova_tasto_e_mio();
    prova_rilascio_dopo_accensione_a_tasto_gia_giu();
    prova_giro_pixel_permille_pixel();
    prova_rilascia_tutto();
    prova_rilascia_tutto_al_massimo();
    prova_caricamento_fallito_svuota();
    prova_impara_tocco();
    prova_impara_joystick();
    prova_impara_punto_ancora_e_fallito();
    prova_impara_raggio_uguale_in_ogni_direzione();
    prova_impara_raggio_ridotto();
    prova_impara_raggio_ridotto_per_asse();
    prova_impara_raggio_zero_rifiutato();
    prova_impara_annulla();
    prova_impara_rifiuta_joystick();
    prova_impara_rifiuta_joystick_verso_opposto();
    prova_salva_e_rileggi();
    prova_salva_e_rileggi_nome_esteso();
    prova_salva_conserva_commenti_in_testa();
    prova_salva_commento_troppo_lungo();

    remove("test-mappa-tmp.txt");
    if (falliti) {
        printf("%d prove fallite\n", falliti);
        return 1;
    }
    printf("tutte le prove passate\n");
    return 0;
}
