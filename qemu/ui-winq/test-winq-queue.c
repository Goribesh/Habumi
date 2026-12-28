/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-winq-queue.c -- tests for the queue between the two threads.
 *
 * Like test-winq-coord.c: a CHECK macro with a counter instead of assert().
 * assert stops on the first failure and disappears under NDEBUG, and here --
 * where a bug is SILENT -- it helps to see every broken case in one shot.
 *
 * No QEMU includes, which is also the property this test exists to defend:
 * see the comment at the top of winq-queue.h. */
#include <stdio.h>
#include <string.h>
#include "winq-queue.h"

static int passati, falliti;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            passati++;                                                       \
        } else {                                                             \
            falliti++;                                                       \
            printf("FALLITO %s:%d: ", __FILE__, __LINE__);                   \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

static WinqRec puntatore(uint32_t id, int x, int y, int tocco)
{
    WinqRec r;

    memset(&r, 0, sizeof(r));
    r.tipo = WINQ_REC_PUNTATORE;
    r.id = id;
    r.x = x;
    r.y = y;
    r.tocco = tocco;
    r.pos_valida = true;
    return r;
}

static void svuota(void)
{
    WinqRec r;

    while (winq_coda_prendi(&r)) {
        /* nothing: just leaves the queue empty for the next test */
    }
}

/* An empty queue delivers nothing and does not fabricate a record. */
static void prova_vuota(void)
{
    WinqRec r;

    memset(&r, 0, sizeof(r));
    r.tipo = 12345;
    CHECK(!winq_coda_prendi(&r), "una coda vuota ha consegnato qualcosa");
    CHECK(r.tipo == 12345, "prendi ha toccato *r pur non avendo niente da dare");
}

/* ORDERING IS THE PRIMARY INVARIANT. A BEGIN and its END must come out in the
 * order they went in: reversing them leaves Android believing a finger is
 * still down, which is the most expensive bug in this domain -- the same one
 * the BTN_TOUCH compensation exists to prevent. */
static void prova_ordine(void)
{
    WinqRec r;
    int i;

    svuota();
    for (i = 0; i < 50; i++) {
        int t = (i == 0) ? WINQ_TOCCO_BEGIN
                         : ((i == 49) ? WINQ_TOCCO_END : WINQ_TOCCO_UPDATE);
        WinqRec p = puntatore(7, i, i * 2, t);

        CHECK(winq_coda_metti(&p), "metti ha rifiutato il record %d", i);
    }
    for (i = 0; i < 50; i++) {
        CHECK(winq_coda_prendi(&r), "prendi ha finito presto al record %d", i);
        CHECK(r.x == i && r.y == i * 2, "record %d fuori ordine: x=%d y=%d",
              i, r.x, r.y);
    }
    CHECK(r.tocco == WINQ_TOCCO_END, "l'ultimo consegnato non era l'END");
    CHECK(!winq_coda_prendi(&r), "la coda doveva essere vuota");
}

/* A full queue REFUSES rather than overwriting: overwriting the oldest entry
 * would drop the very BEGIN whose END is on its way. */
static void prova_piena(void)
{
    WinqRec r;
    int i;

    svuota();
    for (i = 0; i < WINQ_CODA_QUANTI; i++) {
        WinqRec p = puntatore(1, i, 0, WINQ_TOCCO_UPDATE);

        CHECK(winq_coda_metti(&p), "metti ha rifiutato al record %d di %d",
              i, WINQ_CODA_QUANTI);
    }
    r = puntatore(1, 999, 0, WINQ_TOCCO_UPDATE);
    CHECK(!winq_coda_metti(&r), "la coda piena ha accettato un record in piu'");

    /* And the oldest is still the oldest: no overwrite. */
    CHECK(winq_coda_prendi(&r), "la coda piena non consegna");
    CHECK(r.x == 0, "il piu' vecchio e' stato sovrascritto: x=%d", r.x);
}

/* Drained and refilled: indices wrap around without losing anything. */
static void prova_giro(void)
{
    WinqRec r;
    int i;

    svuota();
    for (i = 0; i < WINQ_CODA_QUANTI * 3; i++) {
        WinqRec p = puntatore(2, i, 0, WINQ_TOCCO_UPDATE);

        CHECK(winq_coda_metti(&p), "giro: metti rifiutato a %d", i);
        CHECK(winq_coda_prendi(&r), "giro: prendi vuoto a %d", i);
        CHECK(r.x == i, "giro: valore sbagliato a %d: %d", i, r.x);
    }
}

/* Every record type passes through intact, field by field. A field lost here
 * becomes a dropped key or a window that fails to resize. */
static void prova_tipi(void)
{
    WinqRec r, u;

    svuota();

    memset(&u, 0, sizeof(u));
    u.tipo = WINQ_REC_TASTO;
    u.vk = 0x41;
    u.info = 0x1e0001;
    u.premuto = true;
    CHECK(winq_coda_metti(&u), "tasto rifiutato");

    memset(&u, 0, sizeof(u));
    u.tipo = WINQ_REC_ROTELLA;
    u.delta = -120;
    CHECK(winq_coda_metti(&u), "rotella rifiutata");

    memset(&u, 0, sizeof(u));
    u.tipo = WINQ_REC_DIMENSIONE;
    u.w = 2560;
    u.h = 1600;
    CHECK(winq_coda_metti(&u), "dimensione rifiutata");

    memset(&u, 0, sizeof(u));
    u.tipo = WINQ_REC_ESPONI;
    CHECK(winq_coda_metti(&u), "esponi rifiutato");

    memset(&u, 0, sizeof(u));
    u.tipo = WINQ_REC_CHIUSURA;
    u.guscio_ha_risposto = true;
    u.inatteso = false;
    CHECK(winq_coda_metti(&u), "chiusura rifiutata");

    CHECK(winq_coda_prendi(&r) && r.tipo == WINQ_REC_TASTO && r.vk == 0x41 &&
          r.info == 0x1e0001 && r.premuto, "il tasto non e' tornato intero");
    CHECK(winq_coda_prendi(&r) && r.tipo == WINQ_REC_ROTELLA && r.delta == -120,
          "la rotella non e' tornata intera");
    CHECK(winq_coda_prendi(&r) && r.tipo == WINQ_REC_DIMENSIONE &&
          r.w == 2560 && r.h == 1600, "la dimensione non e' tornata intera");
    CHECK(winq_coda_prendi(&r) && r.tipo == WINQ_REC_ESPONI,
          "esponi non e' tornato");
    CHECK(winq_coda_prendi(&r) && r.tipo == WINQ_REC_CHIUSURA &&
          r.guscio_ha_risposto && !r.inatteso,
          "la chiusura non e' tornata intera");
}

/* The two close booleans are distinct and must stay that way: one means
 * "the user closed the window", the other "the message loop died on its own",
 * and the consumer takes two different paths. */
static void prova_chiusura_inattesa(void)
{
    WinqRec r, u;

    svuota();
    memset(&u, 0, sizeof(u));
    u.tipo = WINQ_REC_CHIUSURA;
    u.guscio_ha_risposto = false;
    u.inatteso = true;
    CHECK(winq_coda_metti(&u), "chiusura inattesa rifiutata");
    CHECK(winq_coda_prendi(&r) && r.inatteso && !r.guscio_ha_risposto,
          "i due booleani della chiusura si sono confusi");
}

/* The invalid-position flag survives: this is the failed GetPointerInfo
 * branch, where the consumer must reuse the slot's last known position.
 * If it were lost, a finger would release at coordinates (0,0). */
static void prova_posizione_non_valida(void)
{
    WinqRec r, u;

    svuota();
    u = puntatore(9, 0, 0, WINQ_TOCCO_END);
    u.pos_valida = false;
    CHECK(winq_coda_metti(&u), "record senza posizione rifiutato");
    CHECK(winq_coda_prendi(&r) && !r.pos_valida,
          "pos_valida e' stata persa per strada");
}

static void prova_scartati(void)
{
    unsigned long prima = winq_coda_scartati();

    winq_coda_conta_scarto();
    winq_coda_conta_scarto();
    CHECK(winq_coda_scartati() == prima + 2,
          "il contatore degli scarti non avanza: %lu", winq_coda_scartati());
}

int main(void)
{
    winq_coda_init();

    prova_vuota();
    prova_ordine();
    prova_piena();
    prova_giro();
    prova_tipi();
    prova_chiusura_inattesa();
    prova_posizione_non_valida();
    prova_scartati();

    printf("test-winq-coda: %d su %d passati\n", passati, passati + falliti);
    return falliti ? 1 : 0;
}
