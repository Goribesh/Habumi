/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-keymap.c -- see winq-keymap.h for the boundary this file respects. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "winq-keymap.h"

typedef struct {
    int     vk;          /* Windows virtual-key code */
    int32_t x_pm, y_pm;
    bool    giu;         /* the synthetic finger is currently down */
} MappaTocco;

struct Mappa {
    MappaTocco tocchi[MAPPA_TOCCHI_MAX];
    int        n_tocchi;

    bool       joy_c_e;
    int        joy_vk[4];        /* up, left, down, right */
    bool       joy_premuto[4];
    int32_t    joy_cx, joy_cy, joy_r;
    bool       joy_giu;

    /* Client-area dimensions in pixels, zero until someone supplies them.
     * See mappa_imposta_proporzioni in winq-keymap.h: used to keep the
     * joystick radius ROUND, since the format expresses it in per mille of the
     * short side while coordinates are in per mille of both sides. */
    int32_t    prop_w, prop_h;

    /* learn mode */
    bool            imp_attivo;
    MappaImparaTipo imp_tipo;
    int             imp_vk;
    bool            imp_ha_centro;
    int32_t         imp_cx, imp_cy;

    /* Radius of the LAST completed joystick learn mode: what the gesture
     * MEASURED and what ended up in the map. They differ when
     * raggio_dentro_area had to clamp it, which is the only way the caller can
     * notice -- see mappa_impara_raggio. */
    bool            imp_r_noto;
    int32_t         imp_r_misurato, imp_r_usato;
};

/* CLOSED list of key names. Any name outside it is a parse error, not a
 * silently ignored key: a map where a line does nothing without saying so is
 * worse than a rejected map. */
static const struct { const char *nome; int vk; } tasti[] = {
    /* English names come first: vk_a_nome writes them into new profiles.
     * Older spellings remain readable in existing profiles. */
    { "SPACE", 0x20 }, { "ENTER", 0x0D }, { "SHIFT", 0x10 },
    { "UP", 0x26 }, { "DOWN", 0x28 }, { "LEFT", 0x25 }, { "RIGHT", 0x27 },
    { "SPAZIO", 0x20 }, { "INVIO", 0x0D }, { "MAIUSC", 0x10 },
    { "CTRL", 0x11 }, { "ALT", 0x12 }, { "TAB", 0x09 }, { "ESC", 0x1B },
    { "SU", 0x26 }, { "GIU", 0x28 }, { "SINISTRA", 0x25 }, { "DESTRA", 0x27 },
    { "F1", 0x70 }, { "F2", 0x71 }, { "F3", 0x72 }, { "F4", 0x73 },
    { "F5", 0x74 }, { "F6", 0x75 }, { "F7", 0x76 }, { "F8", 0x77 },
    { "F9", 0x78 }, { "F10", 0x79 }, { "F11", 0x7A }, { "F12", 0x7B }
};

/* Returns the virtual-key code, or -1 if the name is unrecognized. */
static int nome_a_vk(const char *s)
{
    size_t i;

    if (s[0] && !s[1]) {
        if (s[0] >= 'A' && s[0] <= 'Z') return s[0];
        if (s[0] >= '0' && s[0] <= '9') return s[0];
    }
    for (i = 0; i < sizeof(tasti) / sizeof(tasti[0]); i++) {
        if (!strcmp(s, tasti[i].nome)) return tasti[i].vk;
    }
    return -1;
}

/* Inverse of nome_a_vk, for keys with long names. Returns NULL for letters
 * and digits, which write themselves. */
static const char *vk_a_nome(int vk)
{
    size_t i;
    for (i = 0; i < sizeof(tasti) / sizeof(tasti[0]); i++) {
        if (tasti[i].vk == vk) return tasti[i].nome;
    }
    return NULL;
}

Mappa *mappa_crea(void)
{
    Mappa *m = calloc(1, sizeof(*m));
    return m;
}

void mappa_distruggi(Mappa *m)
{
    free(m);
}

void mappa_imposta_proporzioni(Mappa *m, int larghezza_px, int altezza_px)
{
    /* A non-positive dimension (minimized window) is recorded as "unknown":
     * see winq-keymap.h. Do not keep the last good value, or the module would
     * keep answering with dimensions that no longer match the client area and
     * nobody would know where they came from. */
    if (larghezza_px <= 0 || altezza_px <= 0) {
        m->prop_w = 0;
        m->prop_h = 0;
        return;
    }
    m->prop_w = larghezza_px;
    m->prop_h = altezza_px;
}

/* Short side in pixels, or zero if dimensions are unknown. */
static int32_t lato_corto(const Mappa *m)
{
    if (m->prop_w <= 0 || m->prop_h <= 0) return 0;
    return m->prop_w < m->prop_h ? m->prop_w : m->prop_h;
}

/* A length in per mille of the SHORT SIDE -> the same length in per mille of
 * width (pm_x) or height (pm_y). v must be >= 0: the caller applies the sign
 * AFTER, or integer division's truncation toward zero would make the two
 * directions asymmetric.
 *
 * When dimensions are unknown, returns v: the pre-conversion behavior, i.e.
 * the right answer on a square area. */
static int32_t pm_x_da_corto(const Mappa *m, int32_t v)
{
    int32_t corto = lato_corto(m);
    if (!corto) return v;
    return (int32_t)(((int64_t)v * corto + m->prop_w / 2) / m->prop_w);
}

static int32_t pm_y_da_corto(const Mappa *m, int32_t v)
{
    int32_t corto = lato_corto(m);
    if (!corto) return v;
    return (int32_t)(((int64_t)v * corto + m->prop_h / 2) / m->prop_h);
}

/* Inverse of the two functions above, for learn mode: a length in per mille
 * of width (or height) -> per mille of the short side. Lets us measure the
 * radius from two clicks without mixing apples and oranges -- without it, the
 * same visual gesture would give nearly double the radius depending on
 * direction. */
static int32_t corto_da_pm_x(const Mappa *m, int32_t v)
{
    int32_t corto = lato_corto(m);
    if (!corto) return v;
    return (int32_t)(((int64_t)v * m->prop_w + corto / 2) / corto);
}

static int32_t corto_da_pm_y(const Mappa *m, int32_t v)
{
    int32_t corto = lato_corto(m);
    if (!corto) return v;
    return (int32_t)(((int64_t)v * m->prop_h + corto / 2) / corto);
}

int mappa_pm_a_px(int pm, int lato_px)
{
    int64_t px;

    if (lato_px <= 0) return 0;
    px = ((int64_t)pm * lato_px + 500) / 1000;
    /* Saturation, not truncation: see winq-keymap.h. 1000 per mille is legal
     * in the format and must point to the LAST pixel, not the first one out. */
    if (px > lato_px - 1) px = lato_px - 1;
    if (px < 0) px = 0;
    return (int)px;
}

int mappa_px_a_pm(int px, int lato_px)
{
    int64_t pm;

    if (lato_px <= 0) return 0;
    pm = ((int64_t)px * 1000 + lato_px / 2) / lato_px;
    if (pm > 1000) pm = 1000;
    if (pm < 0) pm = 0;
    return (int)pm;
}

static bool in_intervallo(int v) { return v >= 0 && v <= 1000; }

/* True if after the last parsed field only whitespace or a comment remains. */
static bool resto_vuoto(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    return *s == '\0' || *s == '#';
}

bool mappa_carica(Mappa *m, const char *percorso,
                  char *errore, size_t errore_n, int *riga)
{
    FILE *f;
    char linea[256];
    int n = 0;
    /* Client-area dimensions do NOT come from the file and survive every reset
     * in here, succeeded or failed: they are a window property. Losing them
     * would mean picking a profile from the menu secretly reverts to an
     * elliptical stick until the next resize -- a bug appearing and
     * vanishing for no apparent reason. */
    int32_t prop_w = m->prop_w, prop_h = m->prop_h;

    /* Reset IMMEDIATELY: whatever goes wrong below, the remaining map is empty
     * rather than the previous one. See the comment in the header. */
    memset(m, 0, sizeof(*m));
    m->prop_w = prop_w;
    m->prop_h = prop_h;
    *riga = 0;
    errore[0] = '\0';

    f = fopen(percorso, "rb");
    if (!f) {
        snprintf(errore, errore_n, "Cannot open %s", percorso);
        return false;
    }

    while (fgets(linea, sizeof(linea), f)) {
        char parola[64], tasti_joy[16];
        int a, b, c, consumati;
        char *p = linea;

        n++;
        /* THE COUNTER COUNTS PHYSICAL LINES, not fgets calls, and to do that it
         * must notice when a line does not fit in the buffer. Without this
         * check the TAIL of a long line was parsed as its own line: line
         * numbers drifted for the rest of the file and -- worse -- a plain long
         * COMMENT rejected the file with "unrecognized line", because its tail
         * no longer started with '#'.
         *
         * A missing '\n' alone is not enough: the last line of a file may
         * legitimately omit it. Peek at the next byte instead of feof(), which
         * is not set yet after an fgets that filled the buffer exactly. */
        if (!strchr(linea, '\n')) {
            int prossimo = fgetc(f);

            if (prossimo != EOF) {
                ungetc(prossimo, f);
                snprintf(errore, errore_n, "Line too long (more than %d characters)",
                         (int)sizeof(linea) - 1);
                goto male;
            }
        }
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') continue;

        /* Extra fields are caught with %n rather than an sscanf counting
         * fields: "%15s %d %d %d %63s" on a "touch" line would consume "touch"
         * with the first %s and immediately fail on %d, so it would NEVER fire
         * and "touch Q 100 100 100" would be accepted. %n reports where
         * parsing stopped, and we inspect what remains. */
        consumati = 0;
        if (sscanf(p, "touch %63s %d %d %n", parola, &a, &b, &consumati) == 3
            && consumati > 0) {
            int vk = nome_a_vk(parola), i;
            if (!resto_vuoto(p + consumati)) {
                snprintf(errore, errore_n, "Extra fields");
                goto male;
            }
            if (vk < 0) {
                snprintf(errore, errore_n, "Unknown key: %s", parola);
                goto male;
            }
            /* A key that is ALREADY one of the four joystick keys cannot also
             * have a touch: mappa_tasto always checks the joystick branch
             * first, so the touch would never fire and the line declaring it
             * would be a silently half-working map. Reject the file instead of
             * inventing a precedence order. */
            if (m->joy_c_e) {
                for (i = 0; i < 4; i++) {
                    if (m->joy_vk[i] == vk) {
                        snprintf(errore, errore_n,
                                 "Key %s is also assigned to the joystick", parola);
                        goto male;
                    }
                }
            }
            if (!in_intervallo(a) || !in_intervallo(b)) {
                snprintf(errore, errore_n, "Coordinate outside 0..1000");
                goto male;
            }
            for (i = 0; i < m->n_tocchi; i++) {
                if (m->tocchi[i].vk == vk) {
                    snprintf(errore, errore_n, "Key %s is already assigned", parola);
                    goto male;
                }
            }
            if (m->n_tocchi >= MAPPA_TOCCHI_MAX) {
                snprintf(errore, errore_n, "More than %d touch mappings", MAPPA_TOCCHI_MAX);
                goto male;
            }
            m->tocchi[m->n_tocchi].vk = vk;
            m->tocchi[m->n_tocchi].x_pm = a;
            m->tocchi[m->n_tocchi].y_pm = b;
            m->n_tocchi++;
            continue;
        }

        consumati = 0;
        if (sscanf(p, "joystick %15s %d %d %d %n",
                   tasti_joy, &a, &b, &c, &consumati) == 4 && consumati > 0) {
            int i, j;
            int32_t rx, ry;
            if (!resto_vuoto(p + consumati)) {
                snprintf(errore, errore_n, "Extra fields");
                goto male;
            }
            if (m->joy_c_e) {
                snprintf(errore, errore_n, "Only one joystick is allowed per profile");
                goto male;
            }
            if (strlen(tasti_joy) != 4) {
                snprintf(errore, errore_n, "The joystick requires four keys");
                goto male;
            }
            for (i = 0; i < 4; i++) {
                char uno[2]; uno[0] = tasti_joy[i]; uno[1] = '\0';
                m->joy_vk[i] = nome_a_vk(uno);
                if (m->joy_vk[i] < 0) {
                    snprintf(errore, errore_n, "Unknown key: %s", uno);
                    goto male;
                }
            }
            /* All four keys must be DISTINCT. "joystick WWWW" passed every
             * other check and produced three dead slots out of four:
             * mappa_tasto finds the first match and returns, so W would only
             * be "up" and the other three directions would not exist, with
             * nothing saying so. */
            for (i = 0; i < 4; i++) {
                for (j = i + 1; j < 4; j++) {
                    if (m->joy_vk[i] == m->joy_vk[j]) {
                        snprintf(errore, errore_n,
                                 "The four joystick keys must be "
                                 "different: %c is repeated", tasti_joy[i]);
                        goto male;
                    }
                }
            }
            /* Same check as the "touch" branch above, in the opposite order:
             * the file may declare touches first and then the joystick that
             * contains them, and the collision must be rejected in both
             * orders. */
            for (i = 0; i < 4; i++) {
                for (j = 0; j < m->n_tocchi; j++) {
                    if (m->tocchi[j].vk == m->joy_vk[i]) {
                        char uno[2]; uno[0] = tasti_joy[i]; uno[1] = '\0';
                        snprintf(errore, errore_n,
                                 "key %s is also in a touch", uno);
                        goto male;
                    }
                }
            }
            if (!in_intervallo(a) || !in_intervallo(b) || !in_intervallo(c)) {
                snprintf(errore, errore_n, "Coordinate outside 0..1000");
                goto male;
            }
            /* THE CIRCLE IS VALIDATED AS A WHOLE, not one field at a time.
             * With the three fields checked separately, "joystick WASD 200 750
             * 250" passed: pressing A put the finger at -50 per mille, the
             * conversion produced a negative client coordinate, and the record
             * was DROPPED downstream. Up, down, and right worked, left did not,
             * and nothing said why. Reject the file with line number, as for
             * any other out-of-range coordinate (spec section 12).
             *
             * AND VALIDATE PER AXIS, using the SAME two conversions
             * joy_posizione will use at runtime. The radius is in per mille of
             * the SHORT SIDE, cx and cy in per mille of their own axes:
             * comparing them directly mixes apples and oranges. On 1600x900
             * "joystick WASD 150 500 200" was rejected as extending outside
             * the area, yet pressing A puts the finger at
             * 150 - pm_x_da_corto(200) = 37 per mille, well inside: a valid
             * hand-written profile stopped loading ENTIRELY, with an untrue
             * message.
             *
             * When dimensions are not yet known pm_*_da_corto return the
             * radius unchanged, i.e. the SQUARE case: the exact previous
             * check, which is right there. */
            rx = pm_x_da_corto(m, c);
            ry = pm_y_da_corto(m, c);
            if (a - rx < 0 || a + rx > 1000 || b - ry < 0 || b + ry > 1000) {
                snprintf(errore, errore_n,
                         "The joystick extends outside the area: cx+-r and cy+-r must "
                         "stay within 0..1000");
                goto male;
            }
            m->joy_cx = a; m->joy_cy = b; m->joy_r = c;
            m->joy_c_e = true;
            continue;
        }

        snprintf(errore, errore_n, "Unrecognized line");
    male:
        *riga = n;
        fclose(f);
        memset(m, 0, sizeof(*m));
        m->prop_w = prop_w;
        m->prop_h = prop_h;
        return false;
    }

    fclose(f);
    return true;
}

/* Joystick finger position, in per mille.
 *
 * Direction is the sum of the pressed keys' unit vectors, NORMALIZED. Without
 * normalizing, W+D would give 1.41x the radius and the finger would leave the
 * stick area: cardinal directions would work and diagonals would not, the
 * worst way to break because it looks like a game bug.
 *
 * 707/1000 is 1/sqrt(2) in integer arithmetic: error is under one per mille,
 * the tolerance declared in the spec. */
static void joy_posizione(const Mappa *m, int32_t *x, int32_t *y)
{
    int dx = 0, dy = 0;
    int32_t d = m->joy_r;

    if (m->joy_premuto[0]) dy -= 1;   /* up */
    if (m->joy_premuto[1]) dx -= 1;   /* left */
    if (m->joy_premuto[2]) dy += 1;   /* down */
    if (m->joy_premuto[3]) dx += 1;   /* right */

    if (dx && dy) {
        d = (d * 707 + 500) / 1000;
    }
    /* The radius is in per mille of the SHORT SIDE and must be converted PER
     * AXIS, or the stick is an ellipse: on 1600x900 with radius 120, adding it
     * raw to cx and cy moves the finger 192 px right and 108 px up. Diagonal
     * normalization above exists specifically to keep the finger on a CIRCLE,
     * and without this conversion the circle reopened into an ellipse in
     * pixels immediately afterward. See mappa_imposta_proporzioni. */
    *x = m->joy_cx + dx * pm_x_da_corto(m, d);
    *y = m->joy_cy + dy * pm_y_da_corto(m, d);
}

/* What joy_qualcuno_premuto would be AFTER setting joy_premuto[i] to
 * "premuto", computed WITHOUT writing it yet. mappa_tasto uses it to know how
 * many actions it will need to emit before checking az_max: mutating state
 * first and discovering az_max is too small only afterward would return zero
 * actions with m->joy_premuto (and sometimes joy_giu) already changed, so the
 * next call would see state the caller never observed -- the stuck finger or
 * spurious BEGIN described in the review finding. */
static bool joy_qualcuno_premuto_dopo(const Mappa *m, int i, bool premuto)
{
    int k;

    if (premuto) return true;
    for (k = 0; k < 4; k++) {
        if (k != i && m->joy_premuto[k]) return true;
    }
    return false;
}

int mappa_tasto(Mappa *m, int vk, bool premuto, bool ripetizione,
                MappaAzione *az, int az_max)
{
    int n = 0, i;

    /* Windows sends repeated WM_KEYDOWN while a key is held. Without this line
     * a held touch would become a burst of BEGINs. */
    if (ripetizione) {
        return 0;
    }

    if (m->joy_c_e) {
        for (i = 0; i < 4; i++) {
            bool giu_dopo;
            int necessarie;

            if (m->joy_vk[i] != vk) continue;
            if (m->joy_premuto[i] == premuto) return 0;  /* nothing changed */

            /* Check az_max HERE, before touching m->joy_premuto: the touch
             * branch below already does it that way, and on this branch the
             * wrong order is how a rejected release leaves joy_giu true
             * forever (no END ever reaches the caller) and a rejected press
             * makes the next key look like "the first", emitting a spurious
             * second BEGIN. */
            giu_dopo = joy_qualcuno_premuto_dopo(m, i, premuto);
            necessarie = (!m->joy_giu && giu_dopo) ? 2 : 1;
            if (az_max < necessarie) return 0;

            m->joy_premuto[i] = premuto;

            if (!m->joy_giu && giu_dopo) {
                az[n].tipo = MAPPA_AZ_BEGIN;
                az[n].id = MAPPA_ID_JOYSTICK;
                az[n].x_pm = m->joy_cx;
                az[n].y_pm = m->joy_cy;
                n++;
                az[n].tipo = MAPPA_AZ_UPDATE;
                az[n].id = MAPPA_ID_JOYSTICK;
                joy_posizione(m, &az[n].x_pm, &az[n].y_pm);
                n++;
                m->joy_giu = true;
            } else if (m->joy_giu && !giu_dopo) {
                az[n].tipo = MAPPA_AZ_END;
                az[n].id = MAPPA_ID_JOYSTICK;
                n++;
                m->joy_giu = false;
            } else if (m->joy_giu) {
                az[n].tipo = MAPPA_AZ_UPDATE;
                az[n].id = MAPPA_ID_JOYSTICK;
                joy_posizione(m, &az[n].x_pm, &az[n].y_pm);
                n++;
            }
            return n;
        }
    }

    for (i = 0; i < m->n_tocchi; i++) {
        if (m->tocchi[i].vk != vk) continue;
        if (m->tocchi[i].giu == premuto) return 0;
        if (az_max < 1) return 0;

        m->tocchi[i].giu = premuto;
        az[0].tipo = premuto ? MAPPA_AZ_BEGIN : MAPPA_AZ_END;
        az[0].id = MAPPA_ID_TOCCO(i);
        az[0].x_pm = m->tocchi[i].x_pm;
        az[0].y_pm = m->tocchi[i].y_pm;
        return 1;
    }

    return 0;   /* unmapped: caller sends it to the guest as a key */
}

bool mappa_tasto_e_mio(const Mappa *m, int vk)
{
    int i;

    if (m->joy_c_e) {
        for (i = 0; i < 4; i++) {
            if (m->joy_vk[i] == vk) return true;
        }
    }
    for (i = 0; i < m->n_tocchi; i++) {
        if (m->tocchi[i].vk == vk) return true;
    }
    return false;
}

int mappa_rilascia_tutto(Mappa *m, MappaAzione *az, int az_max)
{
    int n = 0, i;

    if (m->joy_giu && n < az_max) {
        az[n].tipo = MAPPA_AZ_END;
        az[n].id = MAPPA_ID_JOYSTICK;
        n++;
        m->joy_giu = false;
        for (i = 0; i < 4; i++) m->joy_premuto[i] = false;
    }
    for (i = 0; i < m->n_tocchi && n < az_max; i++) {
        if (!m->tocchi[i].giu) continue;
        az[n].tipo = MAPPA_AZ_END;
        az[n].id = MAPPA_ID_TOCCO(i);
        n++;
        m->tocchi[i].giu = false;
    }
    return n;
}

bool mappa_impara_inizia(Mappa *m, MappaImparaTipo tipo)
{
    /* The joystick ALWAYS uses W, A, S, D (see mappa_impara_punto): if one of
     * them is already a touch, the conflict is already known here, before any
     * click. Entering learn mode anyway would produce a joystick that
     * mappa_carica rejects as soon as the file is saved and reloaded: refuse
     * entering learn mode instead of waiting for a click to discover the
     * conflict. */
    if (tipo == MAPPA_IMPARA_JOYSTICK) {
        static const int joy_vk[4] = { 'W', 'A', 'S', 'D' };
        int i, j;
        for (i = 0; i < 4; i++) {
            for (j = 0; j < m->n_tocchi; j++) {
                if (m->tocchi[j].vk == joy_vk[i]) return false;
            }
        }
    }
    m->imp_attivo = true;
    m->imp_tipo = tipo;
    m->imp_vk = -1;
    m->imp_ha_centro = false;
    /* Forget the radius from the PREVIOUS learn session: otherwise
     * mappa_impara_raggio would report an old number as if it belonged to this
     * round, and the log would say "radius reduced" on a gesture that reduced
     * nothing. */
    m->imp_r_noto = false;
    return true;
}

bool mappa_impara_raggio(const Mappa *m, int *misurato, int *usato)
{
    if (!m->imp_r_noto) return false;
    if (misurato) *misurato = (int)m->imp_r_misurato;
    if (usato) *usato = (int)m->imp_r_usato;
    return true;
}

bool mappa_impara_annulla(Mappa *m)
{
    bool c_era = m->imp_attivo;
    m->imp_attivo = false;
    return c_era;
}

bool mappa_impara_tasto(Mappa *m, int vk)
{
    int i;

    if (!m->imp_attivo) return false;
    /* Only accept what the reader can parse back: otherwise learn mode would
     * produce a file it then refuses to read. */
    if (!((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') ||
          vk_a_nome(vk) != NULL)) {
        return false;
    }
    /* If the joystick is defined, a touch cannot be assigned to its four keys:
     * the resulting file would fail to reload. prova_impara_rifiuta_joystick
     * covers that round trip. */
    if (m->joy_c_e) {
        for (i = 0; i < 4; i++) {
            if (m->joy_vk[i] == vk) return false;
        }
    }
    m->imp_vk = vk;
    return true;
}

/* Distance between two points, in per mille of the SHORT SIDE -- the radius
 * unit.
 *
 * The two deltas arrive in DIFFERENT units: dx is in per mille of width, dy in
 * per mille of height. Summing their squares as-is mixed apples and oranges,
 * and on a non-square area the same visual gesture yielded nearly double the
 * radius depending on direction -- a stick that comes out differently on every
 * learn session for no obvious reason. Convert both to the radius unit first. */
static int32_t distanza(const Mappa *m, int32_t ax, int32_t ay,
                        int32_t bx, int32_t by)
{
    /* Take absolute value BEFORE converting: those functions round, and
     * integer division truncates toward zero, so a negative delta would yield
     * a different magnitude than the same positive delta. */
    int64_t dx = corto_da_pm_x(m, bx > ax ? bx - ax : ax - bx);
    int64_t dy = corto_da_pm_y(m, by > ay ? by - ay : ay - by);
    int64_t q = dx * dx + dy * dy;
    int32_t r = 0;
    while ((int64_t)(r + 1) * (r + 1) <= q) r++;
    return r;
}

/* Radius clamped to the largest value that keeps the circle inside 0..1000 on
 * both axes. Zero means "no circle fits": the caller (mappa_impara_punto)
 * rejects the click instead of writing a dead stick.
 *
 * mappa_carica REJECTS a joystick extending outside the area (see there), and
 * this mode must not write a file it then refuses to read: same rule already
 * applied to keys in mappa_impara_inizia and mappa_impara_tasto. Clamp instead
 * of rejecting the click, because an edge clicked far from the center is an
 * ambiguous gesture and the largest fitting circle is the closest reading of
 * what was asked.
 *
 * PER AXIS, like the validation in mappa_carica and for the same reason: cx
 * and cy are in per mille of their own axes, the radius in per mille of the
 * SHORT SIDE. The margin is measured on the axes and must be converted to the
 * radius unit BEFORE taking the min, or on a non-square area we clamp by the
 * wrong factor -- too much on one axis, too little on the other, and in the
 * latter case the written file is then rejected by the reader. */
static int32_t raggio_dentro_area(const Mappa *m, int32_t cx, int32_t cy,
                                  int32_t r)
{
    /* Both margins stay in their own axis's unit: that is what mappa_carica
     * compares them against. */
    int32_t lim_x = cx < 1000 - cx ? cx : 1000 - cx;
    int32_t lim_y = cy < 1000 - cy ? cy : 1000 - cy;
    int32_t mx, my, massimo;

    /* A center outside 0..1000 cannot get here -- mappa_px_a_pm clamps and
     * mappa_carica validates -- but a negative margin would mean "no circle
     * fits", so treat it as zero instead of feeding it into conversions where
     * it would flip rounding direction. */
    if (lim_x < 0) lim_x = 0;
    if (lim_y < 0) lim_y = 0;
    mx = corto_da_pm_x(m, lim_x);
    my = corto_da_pm_y(m, lim_y);
    massimo = mx < my ? mx : my;
    /* corto_da_pm_* ROUNDS, so the candidate can exceed the limit by one per
     * mille once converted back. Step down until it truly fits under the EXACT
     * conversion mappa_carica uses: without this, learn mode would go back to
     * producing, by a single per mille, a file the reader rejects -- the bug
     * this function exists to prevent. This loop runs zero or one times. */
    while (massimo > 0 && (pm_x_da_corto(m, massimo) > lim_x ||
                           pm_y_da_corto(m, massimo) > lim_y)) {
        massimo--;
    }
    return r > massimo ? massimo : r;
}

MappaImparaEsito mappa_impara_punto(Mappa *m, int x_pm, int y_pm)
{
    int i;

    if (!m->imp_attivo) return MAPPA_ESITO_FALLITO;

    if (m->imp_tipo == MAPPA_IMPARA_JOYSTICK) {
        int32_t misurato, usato;

        if (!m->imp_ha_centro) {
            m->imp_cx = x_pm;
            m->imp_cy = y_pm;
            m->imp_ha_centro = true;
            return MAPPA_ESITO_ANCORA;  /* second click needed */
        }
        misurato = distanza(m, m->imp_cx, m->imp_cy, x_pm, y_pm);
        usato = raggio_dentro_area(m, m->imp_cx, m->imp_cy, misurato);
        /* ALWAYS record both numbers, even on the failing branch below: they
         * are the caller's only way to know the radius was reduced, and
         * without a log line the clamping is invisible. The non-degenerate
         * case is the most common: a game's stick sits in a CORNER where the
         * allowed maximum is small, so the stick works yet "pulls" a different
         * distance than measured. See mappa_impara_raggio. */
        m->imp_r_noto = true;
        m->imp_r_misurato = misurato;
        m->imp_r_usato = usato;
        if (usato <= 0) {
            /* A ZERO-RADIUS STICK IS DEAD: BEGIN and UPDATE land on the same
             * point, the file reloads with no error, and the game receives no
             * direction. REJECT the click instead of writing it: a failure the
             * caller must report beats a map that loads and does nothing.
             * Reached when the center sits right on an edge (no radius fits)
             * or both clicks hit the same point (nothing to measure). */
            m->imp_attivo = false;
            return MAPPA_ESITO_FALLITO;
        }
        m->joy_c_e = true;
        m->joy_vk[0] = 'W'; m->joy_vk[1] = 'A';
        m->joy_vk[2] = 'S'; m->joy_vk[3] = 'D';
        m->joy_cx = m->imp_cx;
        m->joy_cy = m->imp_cy;
        m->joy_r = usato;
        m->imp_attivo = false;
        return MAPPA_ESITO_FATTO;
    }

    /* The key has not arrived yet: learn mode stays OPEN. Not a failure, but
     * the caller must report it -- a click that does nothing and logs nothing
     * looks like a bug. */
    if (m->imp_vk < 0) return MAPPA_ESITO_ANCORA;

    /* REPLACE if the key already exists: two lines for the same key are a
     * parse error, and this mode must not write an unreadable file. */
    for (i = 0; i < m->n_tocchi; i++) {
        if (m->tocchi[i].vk == m->imp_vk) {
            m->tocchi[i].x_pm = x_pm;
            m->tocchi[i].y_pm = y_pm;
            m->imp_attivo = false;
            return MAPPA_ESITO_FATTO;
        }
    }
    /* No room left: learn mode CLOSES without writing anything. This is the
     * only branch that closes by failing, the one a two-value return used to
     * confuse with "needs another click". */
    if (m->n_tocchi >= MAPPA_TOCCHI_MAX) {
        m->imp_attivo = false;
        return MAPPA_ESITO_FALLITO;
    }
    m->tocchi[m->n_tocchi].vk = m->imp_vk;
    m->tocchi[m->n_tocchi].x_pm = x_pm;
    m->tocchi[m->n_tocchi].y_pm = y_pm;
    m->tocchi[m->n_tocchi].giu = false;
    m->n_tocchi++;
    m->imp_attivo = false;
    return MAPPA_ESITO_FATTO;
}

/* Leading comment block of the existing file, malloc-allocated and terminated
 * with '\n', or NULL if the file does not exist or has none.
 *
 * Read BEFORE mappa_salva opens the file for writing: "wb" truncates it, so
 * reading afterward would see an empty file.
 *
 * Copies raw BYTES without parsing: line endings stay as they were.
 *
 * A COMMENT LINE LONGER THAN THE BUFFER CLOSES THE HEADER and is left out.
 * It would arrive in pieces here, and keeping only the first piece would emit
 * a buffer-length line without a newline: the exact file mappa_carica rejects
 * with "Line too long" -- the same module writing a file it cannot reload,
 * and dropping the tail of the comment besides. The limit matches the READER
 * (see mappa_carica: a physical line must fit in this same buffer, newline
 * included) and applies to comments as to data, so a file accepted by
 * mappa_carica cannot contain one: this only arises after a manual edit
 * between load and save. Limit stated in the spec, section 14. */
static char *testa_commenti(const char *percorso)
{
    FILE *f = fopen(percorso, "rb");
    char linea[256];
    long fine = 0;
    char *testo;
    size_t letti;

    if (!f) return NULL;

    while (fgets(linea, sizeof(linea), f)) {
        const char *p = linea;
        bool intera = strchr(linea, '\n') != NULL;

        if (!intera) {
            /* A missing '\n' has two distinct causes, distinguished as in
             * mappa_carica: the LAST line of a file may legitimately omit it
             * -- in which case the whole line is here and a comment must be
             * preserved -- or the line is longer than the buffer. The next
             * byte tells them apart; feof() is not set yet here. */
            int prossimo = fgetc(f);

            if (prossimo == EOF) {
                intera = true;
            } else {
                ungetc(prossimo, f);
            }
        }
        while (*p == ' ' || *p == '\t') p++;
        if (!intera) {
            break;      /* line too long: header ends BEFORE this line */
        }
        if (*p == '#') {
            /* ftell rather than our own counter: it is where reading actually
             * reached, so it includes any blank lines already skipped below. */
            fine = ftell(f);
            continue;
        }
        /* A blank line neither ends the header nor extends it on its own: if
         * another comment follows, ftell absorbs it; if data follows, it stays
         * out. */
        if (*p == '\n' || *p == '\r' || *p == '\0') continue;
        break;      /* first data line: header ends here */
    }

    if (fine <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    /* +2: terminator, plus a '\n' to append if the file ended without one --
     * without it the first data line would glue onto the last comment and the
     * file would fail to reload. */
    testo = malloc((size_t)fine + 2);
    if (!testo) {
        fclose(f);
        return NULL;
    }
    letti = fread(testo, 1, (size_t)fine, f);
    fclose(f);
    if (letti && testo[letti - 1] != '\n') {
        testo[letti++] = '\n';
    }
    testo[letti] = '\0';
    return testo;
}

bool mappa_salva(Mappa *m, const char *percorso, char *errore, size_t errore_n)
{
    /* BEFORE opening for writing: see testa_commenti. */
    char *testa = testa_commenti(percorso);
    FILE *f = fopen(percorso, "wb");
    bool bene;
    int i;

    errore[0] = '\0';
    if (!f) {
        free(testa);
        snprintf(errore, errore_n, "Cannot write %s", percorso);
        return false;
    }
    /* "wb", not "w": on Windows "w" would translate every \n into \r\n, and the
     * declared format uses LF line endings.
     *
     * Leading comments from the existing file are re-emitted verbatim: without
     * them, the first "learn a key" silently wiped the six format-doc lines in
     * runtime/keymaps/default.txt and any user notes. The fixed header is used
     * only when there was nothing to preserve. */
    if (testa) {
        fputs(testa, f);
        free(testa);
    } else {
        fputs("# Key map -- saved by learn mode\n"
              "# Coordinates are per mille of the client area (0..1000), not pixels.\n"
              "\n", f);
    }
    if (m->joy_c_e) {
        fprintf(f, "joystick %c%c%c%c %d %d %d\n",
                m->joy_vk[0], m->joy_vk[1], m->joy_vk[2], m->joy_vk[3],
                m->joy_cx, m->joy_cy, m->joy_r);
    }
    for (i = 0; i < m->n_tocchi; i++) {
        const char *nome = vk_a_nome(m->tocchi[i].vk);
        if (nome) {
            fprintf(f, "touch %s %d %d\n", nome,
                    m->tocchi[i].x_pm, m->tocchi[i].y_pm);
        } else {
            fprintf(f, "touch %c %d %d\n", (char)m->tocchi[i].vk,
                    m->tocchi[i].x_pm, m->tocchi[i].y_pm);
        }
    }
    /* VERIFY THAT WRITING SUCCEEDED; fopen succeeding is not enough. fputs
     * and fprintf stay silent: the error sticks to the stream and is read via
     * ferror. And much of the data has not even hit disk yet when we reach
     * here -- fclose is what flushes the buffer, so a full disk or unplugged
     * drive fails right THERE, and ignoring its return ignores the likeliest
     * error.
     *
     * "wb" above already TRUNCATED the file: returning true without checking
     * leaves a truncated file on disk while the log claims "map saved". That
     * costs even more now that the file also holds user comments, which cannot
     * be reconstructed from the in-memory map. */
    bene = (ferror(f) == 0);
    if (fclose(f) != 0) {
        bene = false;
    }
    if (!bene) {
        snprintf(errore, errore_n,
                 "Writing %s failed: the file is incomplete",
                 percorso);
        return false;
    }
    return true;
}
