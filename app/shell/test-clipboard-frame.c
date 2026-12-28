/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-clipboard-frame.c -- tests for clipboard framing and the echo guard.
 *
 * Like test-winq-queue.c: a CHECK macro with a counter instead of assert().
 * assert stops at the first failure and disappears under NDEBUG, and here --
 * where every single bug is SILENT because it produces plausible bytes instead
 * of an error -- it pays to see all broken cases in one run.
 *
 * No shell includes and no Windows includes, which is also a property this
 * test exists to defend: see the comment at the top of clipboard-frame.h.
 *
 * LARGE BUFFERS ARE STATIC, never local. An ApEco and the cap-boundary test
 * buffers weigh one mebibyte each, and the default stack on Windows is 1 MiB:
 * as local variables the stack would blow before the first CHECK, crashing in
 * a way that looks nothing like its cause.
 *
 * ACCENTED LETTERS ARE WRITTEN AS \xNN because this file is pure ASCII like
 * every .c in the project -- yet the bytes that go on the wire are the exact
 * UTF-8 Android would send. Each hex escape closes its string literal:
 * "\xC3\xA8" joined directly to a letter that is also a hex digit would be
 * parsed by the compiler as a single longer escape, a bug visible only
 * downstream in the wrong bytes. */
#include <stdio.h>
#include <string.h>
#include "clipboard-frame.h"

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

/* The text that exposes the bug: multiple lines, accents, a three-byte
 * symbol, and the CRLFs that Windows clipboard actually puts between lines.
 * A format that dropped high bytes or stopped at the first \r would pass with
 * "ciao" and fail with this. */
static const char testo_accentato[] =
    "Prima riga: caff" "\xC3\xA8" " e perc" "\xC3\xB2" "\r\n"
    "Seconda riga: 100 " "\xE2\x82\xAC" " gi" "\xC3\xA0" " pagati\r\n"
    "Terza riga: la fine, e sul filo non c'e' nessun terminatore";

#define LUNG_ACCENTATO (sizeof(testo_accentato) - 1)

/* Full round-trip: what is composed is what is extracted, byte for byte. This
 * is the test that holds the others together: if it fails, the others are
 * measuring a format that does not exist. */
static void prova_giro_multiriga(void)
{
    static unsigned char filo[LUNG_ACCENTATO + AP_TRAMA_INTESTAZIONE + 16];
    static char fuori[AP_TETTO_BYTE];
    size_t scritti, lung = 0, usati = 0;

    scritti = ap_trama_componi(testo_accentato, LUNG_ACCENTATO, filo, sizeof(filo));
    CHECK(scritti == LUNG_ACCENTATO + AP_TRAMA_INTESTAZIONE,
          "composti %zu byte invece di %zu", scritti,
          LUNG_ACCENTATO + AP_TRAMA_INTESTAZIONE);

    CHECK(ap_trama_estrai(filo, scritti, fuori, sizeof(fuori), &lung, &usati) == 1,
          "una trama intera non e' stata estratta");
    CHECK(lung == LUNG_ACCENTATO, "lunghezza estratta %zu invece di %zu",
          lung, LUNG_ACCENTATO);
    CHECK(usati == scritti, "usati %zu invece di %zu", usati, scritti);
    CHECK(memcmp(fuori, testo_accentato, LUNG_ACCENTATO) == 0,
          "il testo multiriga accentato non e' tornato identico");
}

/* BYTE ORDER, checked directly.
 *
 * The guest reads the length with DataInputStream.readInt(), which is
 * big-endian by definition; this machine is little-endian. A byte swap does
 * not fail the round-trip above -- which composes and reads with the same
 * code -- and would only show up against the emulator, as a 32 MiB frame.
 * With 258 bytes the four expected bytes are 00 00 01 02, which reversed would
 * be 02 01 00 00: impossible to confuse. */
static void prova_intestazione_big_endian(void)
{
    static char testo[258];
    static unsigned char filo[sizeof(testo) + AP_TRAMA_INTESTAZIONE];
    size_t scritti;

    memset(testo, 'x', sizeof(testo));
    scritti = ap_trama_componi(testo, sizeof(testo), filo, sizeof(filo));
    CHECK(scritti == sizeof(testo) + AP_TRAMA_INTESTAZIONE,
          "258 byte piu' intestazione non ci sono stati: %zu", scritti);
    CHECK(filo[0] == 0x00 && filo[1] == 0x00 && filo[2] == 0x01 && filo[3] == 0x02,
          "intestazione %02x %02x %02x %02x invece di 00 00 01 02",
          filo[0], filo[1], filo[2], filo[3]);
}

/* A FRAME SPLIT ACROSS TWO READS. TCP is a stream, not a message: recv can
 * deliver three bytes now and the rest on the next call, which is the first
 * thing that happens with a long text. Failing to wait reads a half-length
 * and closes a good connection. */
static void prova_spezzata(void)
{
    static unsigned char filo[256];
    static char fuori[256];
    const char *testo = "una trama sola, consegnata a pezzi";
    size_t n = strlen(testo);
    size_t scritti, lung, usati;

    scritti = ap_trama_componi(testo, n, filo, sizeof(filo));
    CHECK(scritti == n + AP_TRAMA_INTESTAZIONE, "composizione fallita: %zu", scritti);

    /* Incomplete header: we do not even know how much to wait for. */
    lung = 12345;
    usati = 54321;
    CHECK(ap_trama_estrai(filo, 2, fuori, sizeof(fuori), &lung, &usati) == 0,
          "due soli byte sono bastati per dichiarare una trama");
    CHECK(lung == 12345 && usati == 54321,
          "con 0 sono stati toccati *lung o *usati: %zu %zu", lung, usati);

    /* Complete header, missing body. */
    CHECK(ap_trama_estrai(filo, AP_TRAMA_INTESTAZIONE, fuori, sizeof(fuori),
                          &lung, &usati) == 0,
          "la sola intestazione e' bastata per dichiarare una trama");

    /* One byte short: the boundary where <= instead of < hides. */
    CHECK(ap_trama_estrai(filo, scritti - 1, fuori, sizeof(fuori), &lung, &usati) == 0,
          "una trama a cui manca un byte e' stata dichiarata completa");

    /* And now everything has arrived. */
    lung = 0;
    usati = 0;
    CHECK(ap_trama_estrai(filo, scritti, fuori, sizeof(fuori), &lung, &usati) == 1,
          "la trama completa non e' stata estratta");
    CHECK(lung == n && memcmp(fuori, testo, n) == 0,
          "il testo riassemblato non coincide");
    CHECK(usati == scritti, "usati %zu invece di %zu", usati, scritti);
}

/* TWO FRAMES IN THE SAME BUFFER. The flip side of the same problem: two
 * back-to-back copies arrive in a single recv. Discarding the remainder loses
 * the second copy, and the bug only shows up when copying quickly. */
static void prova_due_trame(void)
{
    static unsigned char filo[256];
    static char fuori[256];
    const char *primo = "il primo testo";
    const char *secondo = "il secondo, piu' lungo del primo";
    size_t n1 = strlen(primo), n2 = strlen(secondo);
    size_t a, b, lung, usati, offset;

    a = ap_trama_componi(primo, n1, filo, sizeof(filo));
    CHECK(a > 0, "la prima trama non e' stata composta");
    b = ap_trama_componi(secondo, n2, filo + a, sizeof(filo) - a);
    CHECK(b > 0, "la seconda trama non e' stata composta");

    lung = 0;
    usati = 0;
    CHECK(ap_trama_estrai(filo, a + b, fuori, sizeof(fuori), &lung, &usati) == 1,
          "la prima delle due trame non e' uscita");
    CHECK(lung == n1 && memcmp(fuori, primo, n1) == 0,
          "la prima trama e' uscita sbagliata");
    CHECK(usati == a, "usati %zu invece di %zu: il resto verrebbe disallineato",
          usati, a);

    offset = usati;
    lung = 0;
    usati = 0;
    CHECK(ap_trama_estrai(filo + offset, a + b - offset, fuori, sizeof(fuori),
                          &lung, &usati) == 1,
          "la seconda trama e' stata persa nell'avanzo");
    CHECK(lung == n2 && memcmp(fuori, secondo, n2) == 0,
          "la seconda trama e' uscita sbagliata");
    CHECK(usati == b, "usati %zu invece di %zu sulla seconda", usati, b);

    /* Once both are consumed, nothing remains to report. */
    CHECK(ap_trama_estrai(filo + offset + usati, 0, fuori, sizeof(fuori),
                          &lung, &usati) == 0,
          "da un avanzo vuoto e' uscita una trama");
}

/* A DECLARED LENGTH OVER THE CAP MUST RETURN -1, and must do so LOOKING ONLY
 * AT THE HEADER. Here the buffer contains four bytes and nothing else: if the
 * implementation waited for the announced bytes before checking the cap, it
 * would return 0 and the caller would buffer until running out of memory. The
 * listener binds to 127.0.0.1, so the length can be corrupted or chosen on
 * purpose. */
static void prova_tetto_dichiarato(void)
{
    unsigned char filo[AP_TRAMA_INTESTAZIONE + 8];
    static char fuori[AP_TETTO_BYTE];
    size_t lung = 777, usati = 888;
    uint32_t oltre = (uint32_t)AP_TETTO_BYTE + 1;

    memset(filo, 0, sizeof(filo));
    filo[0] = (unsigned char)(oltre >> 24);
    filo[1] = (unsigned char)(oltre >> 16);
    filo[2] = (unsigned char)(oltre >> 8);
    filo[3] = (unsigned char)oltre;
    CHECK(ap_trama_estrai(filo, sizeof(filo), fuori, sizeof(fuori), &lung, &usati) == -1,
          "un byte oltre il tetto e' stato accettato");
    CHECK(lung == 777 && usati == 888,
          "con -1 sono stati toccati *lung o *usati: %zu %zu", lung, usati);

    /* The real hostile case: four gigabytes announced. */
    filo[0] = 0xFF;
    filo[1] = 0xFF;
    filo[2] = 0xFF;
    filo[3] = 0xFF;
    CHECK(ap_trama_estrai(filo, AP_TRAMA_INTESTAZIONE, fuori, sizeof(fuori),
                          &lung, &usati) == -1,
          "una lunghezza da 4 GiB non ha chiuso la connessione");

    /* And the boundary on the other side: EXACTLY the cap is legitimate, and
     * simply asks for more bytes. A >= instead of > here would drop good
     * connections. */
    filo[0] = (unsigned char)((uint32_t)AP_TETTO_BYTE >> 24);
    filo[1] = (unsigned char)((uint32_t)AP_TETTO_BYTE >> 16);
    filo[2] = (unsigned char)((uint32_t)AP_TETTO_BYTE >> 8);
    filo[3] = (unsigned char)(uint32_t)AP_TETTO_BYTE;
    CHECK(ap_trama_estrai(filo, sizeof(filo), fuori, sizeof(fuori), &lung, &usati) == 0,
          "una trama esattamente al tetto e' stata rifiutata");
}

/* AP_TRAMA_COMPONI REJECTS OVER THE CAP, and rejecting means writing nothing:
 * not a truncated frame that a careless caller would send anyway. The sentinel
 * byte at the start of the buffer is there to catch it.
 *
 * THE BUFFER IS LARGER THAN THE CAP ON PURPOSE, for a reason learned from an
 * induced red test: with a buffer of AP_TETTO_BYTE + 4, a text one byte over
 * the cap is rejected BECAUSE IT DOES NOT FIT, and the test passes identically
 * even with the cap check deleted completely. With spare room, the only
 * possible reason for rejection is the one we want to test. In general: a
 * rejection test must rule out every other reason to reject, or it proves
 * nothing. */
static void prova_componi_tetto(void)
{
    static char grande[AP_TETTO_BYTE + 1];
    static unsigned char filo[AP_TETTO_BYTE + 1 + AP_TRAMA_INTESTAZIONE];
    unsigned char corto[16];
    size_t scritti;

    memset(grande, 'y', sizeof(grande));

    filo[0] = 0xEE;
    scritti = ap_trama_componi(grande, AP_TETTO_BYTE + 1, filo, sizeof(filo));
    CHECK(scritti == 0, "un byte oltre il tetto e' stato composto: %zu", scritti);
    CHECK(filo[0] == 0xEE, "il rifiuto ha scritto lo stesso in dest: e' un troncamento");

    /* Exactly at the cap it composes: the cap is the maximum allowed, not the
     * first forbidden value. */
    scritti = ap_trama_componi(grande, AP_TETTO_BYTE, filo, sizeof(filo));
    CHECK(scritti == AP_TETTO_BYTE + AP_TRAMA_INTESTAZIONE,
          "un testo esattamente al tetto e' stato rifiutato: %zu", scritti);

    /* Destination too small: same refusal, same silence in dest. */
    corto[0] = 0xEE;
    scritti = ap_trama_componi("dodici byte!", 12, corto, 13);
    CHECK(scritti == 0, "dodici byte piu' intestazione sono entrati in tredici: %zu",
          scritti);
    CHECK(corto[0] == 0xEE, "il rifiuto per spazio ha scritto in dest");

    /* Not even the header fits. */
    CHECK(ap_trama_componi("x", 1, corto, 3) == 0,
          "una trama e' stata composta in tre byte");
}

/* Empty text is a legitimate frame of four zero bytes. Not a textbook case:
 * the Windows clipboard can hold an empty string, and a format that tripped
 * over it would drop the connection over nothing. */
static void prova_testo_vuoto(void)
{
    unsigned char filo[8];
    char fuori[8];
    size_t scritti, lung = 9, usati = 9;

    memset(filo, 0xEE, sizeof(filo));
    scritti = ap_trama_componi("", 0, filo, sizeof(filo));
    CHECK(scritti == AP_TRAMA_INTESTAZIONE, "il testo vuoto ha prodotto %zu byte",
          scritti);
    CHECK(filo[0] == 0 && filo[1] == 0 && filo[2] == 0 && filo[3] == 0,
          "la lunghezza zero non e' quattro byte a zero");
    CHECK(ap_trama_estrai(filo, scritti, fuori, sizeof(fuori), &lung, &usati) == 1,
          "la trama vuota non e' stata estratta");
    CHECK(lung == 0 && usati == AP_TRAMA_INTESTAZIONE,
          "trama vuota: lung %zu usati %zu", lung, usati);
}

/* THE TEST THAT MATTERS MOST.
 *
 * Without this guard the two sides bounce the same text back and forth
 * forever: the host writes to the clipboard, Windows notifies the change, the
 * host sends back to the guest, the guest writes to its clipboard, notifies,
 * sends back. The loop does not stop on its own and does not look like a
 * guard bug: it looks like a slow machine. */
static void prova_eco(void)
{
    static ApEco e;

    memset(&e, 0, sizeof(e));

    ap_eco_ricorda(&e, "ciao", 4);
    CHECK(ap_eco_uguale(&e, "ciao", 4),
          "l'ultimo ricevuto non e' stato riconosciuto: l'anello dell'eco e' aperto");
    CHECK(!ap_eco_uguale(&e, "ciaoo", 5),
          "un testo piu' lungo che comincia uguale e' stato scambiato per l'eco");
    CHECK(!ap_eco_uguale(&e, "cia", 3),
          "un prefisso e' stato scambiato per l'eco: si confronta con memcmp, non con strncmp");
    CHECK(!ap_eco_uguale(&e, "ciaa", 4),
          "un byte diverso a pari lunghezza e' passato per uguale");

    /* It is the LAST value, not a set: remembering a new one forgets the old,
     * otherwise re-copying previously seen text would stop working forever. */
    ap_eco_ricorda(&e, "altro testo", 11);
    CHECK(ap_eco_uguale(&e, "altro testo", 11), "il valore nuovo non e' stato ricordato");
    CHECK(!ap_eco_uguale(&e, "ciao", 4), "il valore vecchio e' rimasto attivo");

    /* Comparison is over n bytes, not a C string: an embedded NUL terminates
     * nothing. Keeps memcmp where someone might put strcmp. */
    ap_eco_ricorda(&e, "a\0b", 3);
    CHECK(ap_eco_uguale(&e, "a\0b", 3), "il NUL interno ha rotto il confronto");
    CHECK(!ap_eco_uguale(&e, "a\0c", 3),
          "due testi che differiscono dopo il NUL sono stati confusi");
    CHECK(!ap_eco_uguale(&e, "a", 1), "la lunghezza non e' stata confrontata");
}

/* The guard at and beyond the cap. Nothing beyond the cap can arrive off the
 * wire -- ap_trama_estrai closes first -- yet copying more than a mebibyte
 * into a one-mebibyte field is exactly the bug you do not want to discover in
 * production. The previously remembered value must remain intact: forgetting
 * it would reopen the echo loop just while rejecting something. */
static void prova_eco_al_tetto(void)
{
    static ApEco e;
    static char grande[AP_TETTO_BYTE + 1];

    memset(&e, 0, sizeof(e));
    memset(grande, 'z', sizeof(grande));

    ap_eco_ricorda(&e, grande, AP_TETTO_BYTE);
    CHECK(ap_eco_uguale(&e, grande, AP_TETTO_BYTE),
          "un testo esattamente al tetto non e' stato ricordato");

    ap_eco_ricorda(&e, grande, AP_TETTO_BYTE + 1);
    CHECK(ap_eco_uguale(&e, grande, AP_TETTO_BYTE),
          "un valore oltre il tetto ha cancellato quello che era ricordato");
    CHECK(!ap_eco_uguale(&e, grande, AP_TETTO_BYTE + 1),
          "un valore oltre il tetto risulta ricordato: allora e' stato copiato");
}

int main(void)
{
    prova_giro_multiriga();
    prova_intestazione_big_endian();
    prova_spezzata();
    prova_due_trame();
    prova_tetto_dichiarato();
    prova_componi_tetto();
    prova_testo_vuoto();
    prova_eco();
    prova_eco_al_tetto();

    printf("test-appunti-trama: %d su %d passati\n", passati, passati + falliti);
    return falliti ? 1 : 0;
}
