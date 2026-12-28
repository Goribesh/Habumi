/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-variants.c -- tests for the pure variants module: the text of the two
 * variants, their fixed paths, the state read and written in
 * runtime/variants.txt, and the decision on what is missing to boot.
 *
 * Like test-clipboard-frame.c: a CHECK macro with a counter instead of
 * assert(). assert stops at the first failure; here it pays to see all broken
 * cases in one run, because a file parser that goes wrong usually goes wrong
 * on more than one case at a time.
 *
 * No shell includes and no Windows includes: this file compiles and tests
 * variants.c standalone, with no VM and no emulator, as guaranteed by the
 * empty line in test-shell.sh (see the comment at the top of variants.h).
 *
 * TEMPORARY FILES are written in the current directory and removed, like in
 * test-config.c: there is no Config to load here, but the same line-by-line
 * parsing asks for the same kind of deliberately broken files.
 *
 * THE TWO HASHES used in the tests are the verified facts from
 * .superpowers/sdd/sv-vincoli.md (sha256 of VANILLA and GAPPS 20260403), not
 * invented values: so a test confusing them with a typo is immediately obvious
 * when compared against that file. */
#include <stdio.h>
#include <string.h>
#include "variants.h"

static int passati, falliti;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (cond) {                                                        \
            passati++;                                                     \
        } else {                                                           \
            falliti++;                                                     \
            printf("FALLITO %s:%d: ", __FILE__, __LINE__);                 \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* sha256 of GAPPS 20260403 and VANILLA 20260403, from the verified task facts:
 * 64 hex digits each, counted manually with wc -c before writing them here,
 * because a hash of the wrong length in the test itself would make it fail for
 * the wrong reason. */
#define GAPPS_SHA    "7706b04e815802ac8918c71f1c364b647626f68ba281edf0164db4b5a4166d82"
#define VANILLA_SHA  "c3cf6ab5ded7496761bae4a49fe1a6f691923c5b84818755790f3ae4e239127b"

/* The sha256 of the MAINLINE 20260403 vendor manifest entry, from the same
 * verified facts (.superpowers/sdd/rl-vincoli.md): not an invented value, for
 * the same reason as the two above. */
#define VENDOR_SHA   "bad5e84a2a47b877d8a85f6a212720f5562e3eeb26696bfd0e2de50dab1ec3ba"

static void scrivi(const char *nome, const char *contenuto)
{
    FILE *f = fopen(nome, "wb");
    if (f) {
        fputs(contenuto, f);
        fclose(f);
    }
}

static void prova_testo_e_da_testo(void)
{
    VarNome v;

    CHECK(strcmp(var_testo(VAR_VANILLA), "vanilla") == 0,
          "var_testo(VAR_VANILLA) e' \"%s\" invece di \"vanilla\"",
          var_testo(VAR_VANILLA));
    CHECK(strcmp(var_testo(VAR_GAPPS), "gapps") == 0,
          "var_testo(VAR_GAPPS) e' \"%s\" invece di \"gapps\"",
          var_testo(VAR_GAPPS));

    v = VAR_GAPPS;
    CHECK(var_da_testo("vanilla", &v) == true,
          "\"vanilla\" non e' stato riconosciuto");
    CHECK(v == VAR_VANILLA,
          "\"vanilla\" ha dato %d invece di VAR_VANILLA", (int)v);

    v = VAR_VANILLA;
    CHECK(var_da_testo("gapps", &v) == true,
          "\"gapps\" non e' stato riconosciuto");
    CHECK(v == VAR_GAPPS, "\"gapps\" ha dato %d invece di VAR_GAPPS", (int)v);

    /* Unknown text returns false and does NOT touch *fuori: the caller must
     * be able to distinguish "unknown" from "is vanilla", so it can fall back
     * to vanilla itself and log it, as described in variants.h. */
    v = VAR_GAPPS;
    CHECK(var_da_testo("qualcosa", &v) == false,
          "un testo sconosciuto e' stato accettato come variante");
    CHECK(v == VAR_GAPPS,
          "un testo sconosciuto ha comunque toccato *fuori: %d", (int)v);
}

static void prova_percorsi(void)
{
    const char *immagine = NULL, *dati = NULL;

    var_percorsi(VAR_VANILLA, &immagine, &dati);
    CHECK(strcmp(immagine, "guest/images/android/system.img") == 0,
          "immagine vanilla e' \"%s\"", immagine);
    CHECK(strcmp(dati, "guest/images/android/data.img") == 0,
          "dati vanilla e' \"%s\"", dati);

    var_percorsi(VAR_GAPPS, &immagine, &dati);
    CHECK(strcmp(immagine, "guest/images/android/system-gapps.img") == 0,
          "immagine gapps e' \"%s\"", immagine);
    CHECK(strcmp(dati, "guest/images/android/data-gapps.img") == 0,
          "dati gapps e' \"%s\"", dati);
}

/* A missing file is not an error: it is the state of someone who has not
 * chosen anything yet. VarStato is deliberately dirtied before the call: if
 * var_stato_leggi merely "left things alone" instead of zeroing, the test
 * would catch it immediately. */
static void prova_leggi_file_assente(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "questo-file-di-varianti-non-esiste.txt",
                         errore, sizeof(errore), &riga);
    CHECK(ok, "un file assente e' stato trattato come errore");
    CHECK(s.voci[VAR_VANILLA].file[0] == '\0',
          "la voce vanilla non e' vuota dopo un file assente");
    CHECK(s.voci[VAR_GAPPS].file[0] == '\0',
          "la voce gapps non e' vuota dopo un file assente");
}

static void prova_leggi_entrambe_le_voci(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-varianti-due.txt",
           "# un commento, e la riga vuota che segue si ignorano come\n"
           "# in ogni altro lettore del progetto\n"
           "\n"
           "gapps lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip "
           GAPPS_SHA " 1171824911\n"
           "vanilla lineage-20.0-20260403-VANILLA-waydroid_arm64_only-system.zip "
           VANILLA_SHA " 728517282\n");

    ok = var_stato_leggi(&s, "prova-varianti-due.txt", errore, sizeof(errore),
                         &riga);
    CHECK(ok, "un file con entrambe le voci e' stato rifiutato: %s", errore);

    CHECK(strcmp(s.voci[VAR_GAPPS].file,
                "lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip") == 0,
          "il nome del file gapps e' \"%s\"", s.voci[VAR_GAPPS].file);
    CHECK(strcmp(s.voci[VAR_GAPPS].sha256, GAPPS_SHA) == 0,
          "lo sha256 di gapps e' \"%s\"", s.voci[VAR_GAPPS].sha256);
    CHECK(s.voci[VAR_GAPPS].byte == 1171824911,
          "i byte di gapps sono %llu", (unsigned long long)s.voci[VAR_GAPPS].byte);

    CHECK(strcmp(s.voci[VAR_VANILLA].file,
                "lineage-20.0-20260403-VANILLA-waydroid_arm64_only-system.zip") == 0,
          "il nome del file vanilla e' \"%s\"", s.voci[VAR_VANILLA].file);
    CHECK(strcmp(s.voci[VAR_VANILLA].sha256, VANILLA_SHA) == 0,
          "lo sha256 di vanilla e' \"%s\"", s.voci[VAR_VANILLA].sha256);
    CHECK(s.voci[VAR_VANILLA].byte == 728517282,
          "i byte di vanilla sono %llu",
          (unsigned long long)s.voci[VAR_VANILLA].byte);

    remove("prova-varianti-due.txt");
}

static void prova_leggi_una_sola_voce(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-varianti-una.txt",
           "vanilla lineage-20.0-20260403-VANILLA-waydroid_arm64_only-system.zip "
           VANILLA_SHA " 728517282\n");

    ok = var_stato_leggi(&s, "prova-varianti-una.txt", errore, sizeof(errore),
                         &riga);
    CHECK(ok, "un file con una sola voce e' stato rifiutato: %s", errore);
    CHECK(s.voci[VAR_VANILLA].byte == 728517282,
          "i byte di vanilla sono %llu",
          (unsigned long long)s.voci[VAR_VANILLA].byte);
    CHECK(s.voci[VAR_GAPPS].file[0] == '\0',
          "la voce gapps, mai scritta nel file, non e' vuota");

    remove("prova-varianti-una.txt");
}

/* A malformed line fails the ENTIRE file, with the right line number, and the
 * state returns empty even for the entry parsed cleanly on the previous line:
 * a half-read state would make the app believe it has an image it does not
 * have (see the task comment). Here line 1 is valid and line 2 is missing the
 * byte-size field completely. */
static void prova_leggi_riga_malformata(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-varianti-malformata.txt",
           "gapps lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip "
           GAPPS_SHA " 1171824911\n"
           "vanilla solo-due-campi.zip " VANILLA_SHA "\n");

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "prova-varianti-malformata.txt", errore,
                         sizeof(errore), &riga);
    CHECK(!ok, "una riga con un campo mancante e' stata accettata");
    CHECK(riga == 2, "la riga malformata e' stata segnata come %d invece di 2",
          riga);
    CHECK(errore[0] != '\0', "nessun messaggio d'errore e' stato scritto");
    CHECK(s.voci[VAR_GAPPS].file[0] == '\0',
          "la voce gapps della riga 1, buona, e' rimasta dopo il rifiuto del "
          "file: lo stato non e' tornato vuoto");
    CHECK(s.voci[VAR_VANILLA].file[0] == '\0',
          "la voce vanilla e' rimasta scritta a meta' dopo il rifiuto");

    remove("prova-varianti-malformata.txt");
}

static void prova_leggi_sha256_lunghezza_sbagliata(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;
    /* A 63-digit hash instead of 64: sliced from the real one so the only
     * defect is length and not content. */
    char sha_corta[VAR_SHA256_CIFRE];
    char riga_prova[256];
    memcpy(sha_corta, VANILLA_SHA, sizeof(sha_corta) - 1);
    sha_corta[sizeof(sha_corta) - 1] = '\0';

    snprintf(riga_prova, sizeof(riga_prova), "vanilla file.zip %s 728517282\n",
            sha_corta);
    scrivi("prova-varianti-sha-corta.txt", riga_prova);

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "prova-varianti-sha-corta.txt", errore,
                         sizeof(errore), &riga);
    CHECK(!ok, "uno sha256 di 63 cifre e' stato accettato");
    CHECK(riga == 1, "la riga segnata e' %d invece di 1", riga);
    CHECK(s.voci[VAR_VANILLA].file[0] == '\0',
          "lo stato non e' tornato vuoto dopo il rifiuto");

    remove("prova-varianti-sha-corta.txt");
}

/* Symmetric case to the one above: a 65-digit hash, one more than the expected
 * 64, must be rejected just like one that is too short -- the check
 * strlen(sha_s) != VAR_SHA256_CIFRE must not only check "too few". */
static void prova_leggi_sha256_lunghezza_sbagliata_lunga(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;
    /* VANILLA_SHA (64 digits) with one extra digit appended: the defect is
     * strictly length, like the short case above. */
    char sha_lunga[VAR_SHA256_CIFRE + 2];
    char riga_prova[256];

    memcpy(sha_lunga, VANILLA_SHA, VAR_SHA256_CIFRE);
    sha_lunga[VAR_SHA256_CIFRE] = '0';
    sha_lunga[VAR_SHA256_CIFRE + 1] = '\0';

    snprintf(riga_prova, sizeof(riga_prova), "vanilla file.zip %s 728517282\n",
            sha_lunga);
    scrivi("prova-varianti-sha-lunga.txt", riga_prova);

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "prova-varianti-sha-lunga.txt", errore,
                         sizeof(errore), &riga);
    CHECK(!ok, "uno sha256 di 65 cifre e' stato accettato");
    CHECK(riga == 1, "la riga segnata e' %d invece di 1", riga);
    CHECK(s.voci[VAR_VANILLA].file[0] == '\0',
          "lo stato non e' tornato vuoto dopo il rifiuto");

    remove("prova-varianti-sha-lunga.txt");
}

static void prova_leggi_byte_non_numerici(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-varianti-byte-lettere.txt",
           "gapps file.zip " GAPPS_SHA " dodicimila\n");

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "prova-varianti-byte-lettere.txt", errore,
                         sizeof(errore), &riga);
    CHECK(!ok, "un campo byte non numerico e' stato accettato");
    CHECK(riga == 1, "la riga segnata e' %d invece di 1", riga);

    remove("prova-varianti-byte-lettere.txt");
}

/* A byte field overflowing unsigned long long (24 decimal digits) saturates
 * inside strtoull while *resto is still '\0': only errno signals overflow via
 * ERANGE. If leggi_byte did not check errno, this value would be accepted as
 * ULLONG_MAX instead of rejected as "non-numeric", as the comment above
 * leggi_byte in variants.c specifies. */
static void prova_leggi_byte_overflow(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-varianti-byte-overflow.txt",
           "gapps file.zip " GAPPS_SHA " 999999999999999999999999\n");

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "prova-varianti-byte-overflow.txt", errore,
                         sizeof(errore), &riga);
    CHECK(!ok,
          "un campo byte che eccede unsigned long long e' stato accettato");
    CHECK(riga == 1, "la riga segnata e' %d invece di 1", riga);
    CHECK(s.voci[VAR_GAPPS].file[0] == '\0',
          "lo stato non e' tornato vuoto dopo il rifiuto");

    remove("prova-varianti-byte-overflow.txt");
}

/* A fifth field after the expected four (variant filename sha256 bytes) must
 * fail the line: that is the resto_vuoto branch, which would otherwise
 * silently ignore everything after the fourth field. */
static void prova_leggi_campo_extra(void)
{
    VarStato s;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-varianti-campo-extra.txt",
           "vanilla file.zip " VANILLA_SHA " 728517282 campo-in-piu\n");

    memset(&s, 0xAA, sizeof(s));
    ok = var_stato_leggi(&s, "prova-varianti-campo-extra.txt", errore,
                         sizeof(errore), &riga);
    CHECK(!ok, "una riga con un quinto campo e' stata accettata");
    CHECK(riga == 1, "la riga segnata e' %d invece di 1", riga);
    CHECK(s.voci[VAR_VANILLA].file[0] == '\0',
          "lo stato non e' tornato vuoto dopo il rifiuto");

    remove("prova-varianti-campo-extra.txt");
}

/* Full round-trip: what is written is what is read back, field for field.
 * Tests both the state with both entries and -- because it is a different case
 * for var_stato_scrivi, which must skip empty entries instead of writing a line
 * of empty strings -- the state with a single entry. */
static void prova_scrivi_e_rileggi(void)
{
    VarStato scritta, letta;
    char errore[128];
    int riga = -1;
    bool ok;

    memset(&scritta, 0, sizeof(scritta));
    strcpy(scritta.voci[VAR_VANILLA].file,
          "lineage-20.0-20260403-VANILLA-waydroid_arm64_only-system.zip");
    strcpy(scritta.voci[VAR_VANILLA].sha256, VANILLA_SHA);
    scritta.voci[VAR_VANILLA].byte = 728517282;
    strcpy(scritta.voci[VAR_GAPPS].file,
          "lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip");
    strcpy(scritta.voci[VAR_GAPPS].sha256, GAPPS_SHA);
    scritta.voci[VAR_GAPPS].byte = 1171824911;

    ok = var_stato_scrivi(&scritta, "prova-varianti-scritta.txt", errore,
                         sizeof(errore));
    CHECK(ok, "la scrittura con entrambe le voci e' fallita: %s", errore);

    memset(&letta, 0xAA, sizeof(letta));
    ok = var_stato_leggi(&letta, "prova-varianti-scritta.txt", errore,
                        sizeof(errore), &riga);
    CHECK(ok, "la rilettura e' fallita: %s", errore);
    CHECK(memcmp(&scritta, &letta, sizeof(scritta)) == 0,
          "lo stato riletto non e' identico a quello scritto");

    remove("prova-varianti-scritta.txt");

    /* Single entry: the other must stay empty in both the written state and,
     * after round-trip, the read-back state -- not a line with empty fields. */
    memset(&scritta, 0, sizeof(scritta));
    strcpy(scritta.voci[VAR_GAPPS].file, "solo-gapps.zip");
    strcpy(scritta.voci[VAR_GAPPS].sha256, GAPPS_SHA);
    scritta.voci[VAR_GAPPS].byte = 42;

    ok = var_stato_scrivi(&scritta, "prova-varianti-scritta-una.txt", errore,
                         sizeof(errore));
    CHECK(ok, "la scrittura con una sola voce e' fallita: %s", errore);

    memset(&letta, 0xAA, sizeof(letta));
    ok = var_stato_leggi(&letta, "prova-varianti-scritta-una.txt", errore,
                        sizeof(errore), &riga);
    CHECK(ok, "la rilettura della sola voce e' fallita: %s", errore);
    CHECK(memcmp(&scritta, &letta, sizeof(scritta)) == 0,
          "lo stato con una sola voce non e' tornato identico dopo il giro");

    remove("prova-varianti-scritta-una.txt");
}

/* The "vendor" line: same keyword style as the two variants, but its own field
 * in VarStato (see the comment on VarStato.vendor in variants.h), not an extra
 * VarNome. Two cases: a file without that line -- not an error, just the state
 * of someone who has not downloaded vendor yet -- and the full write/read
 * round-trip, which must match identically like the two variants. */
static void prova_vendor_riga(void)
{
    VarStato scritta, letta;
    char errore[128];
    int riga = -1;
    bool ok;

    scrivi("prova-vendor-assente.txt",
           "vanilla lineage-20.0-20260403-VANILLA-waydroid_arm64_only-system.zip "
           VANILLA_SHA " 728517282\n");
    memset(&letta, 0xAA, sizeof(letta));
    ok = var_stato_leggi(&letta, "prova-vendor-assente.txt", errore,
                        sizeof(errore), &riga);
    CHECK(ok, "un file senza la riga vendor e' stato rifiutato: %s", errore);
    CHECK(letta.vendor.file[0] == '\0',
          "il vendor, mai scritto nel file, non e' vuoto");
    remove("prova-vendor-assente.txt");

    memset(&scritta, 0, sizeof(scritta));
    strcpy(scritta.voci[VAR_VANILLA].file,
          "lineage-20.0-20260403-VANILLA-waydroid_arm64_only-system.zip");
    strcpy(scritta.voci[VAR_VANILLA].sha256, VANILLA_SHA);
    scritta.voci[VAR_VANILLA].byte = 728517282;
    strcpy(scritta.vendor.file,
          "lineage-20.0-20260403-MAINLINE-waydroid_arm64_only-vendor.zip");
    strcpy(scritta.vendor.sha256, VENDOR_SHA);
    scritta.vendor.byte = 77349347;

    ok = var_stato_scrivi(&scritta, "prova-vendor-scritta.txt", errore,
                         sizeof(errore));
    CHECK(ok, "la scrittura con la riga vendor e' fallita: %s", errore);

    memset(&letta, 0xAA, sizeof(letta));
    ok = var_stato_leggi(&letta, "prova-vendor-scritta.txt", errore,
                        sizeof(errore), &riga);
    CHECK(ok, "la rilettura della riga vendor e' fallita: %s", errore);
    CHECK(strcmp(letta.vendor.file, scritta.vendor.file) == 0,
          "il nome del file vendor riletto e' \"%s\"", letta.vendor.file);
    CHECK(strcmp(letta.vendor.sha256, scritta.vendor.sha256) == 0,
          "lo sha256 del vendor riletto e' \"%s\"", letta.vendor.sha256);
    CHECK(letta.vendor.byte == 77349347,
          "i byte del vendor riletti sono %llu",
          (unsigned long long)letta.vendor.byte);
    CHECK(memcmp(&scritta, &letta, sizeof(scritta)) == 0,
          "lo stato riletto (vendor compreso) non e' identico a quello "
          "scritto");

    remove("prova-vendor-scritta.txt");
}

/* Build check (VENDOR_BUILD_ATTESA, in variants.h): no warning on the
 * expected build, and a warning naming it on a different build -- see the
 * comment on VENDOR_BUILD_ATTESA for why (the audio HAL in initramfs is tied
 * to that build). */
static void prova_vendor_build_avviso(void)
{
    char avviso[256];
    bool serve;

    avviso[0] = '\0';
    serve = var_vendor_build_avviso(VENDOR_BUILD_ATTESA, avviso,
                                    sizeof(avviso));
    CHECK(!serve, "la build attesa ha comunque prodotto un avviso: %s",
          avviso);

    avviso[0] = '\0';
    serve = var_vendor_build_avviso(VENDOR_BUILD_ATTESA + 1, avviso,
                                    sizeof(avviso));
    CHECK(serve, "una build diversa da quella attesa non ha prodotto avviso");
    CHECK(avviso[0] != '\0',
          "l'avviso su build diversa e' stato dichiarato ma il testo e' "
          "vuoto");
}

/* Converts lowercase hex string s to all-uppercase into dest (which must have
 * at least strlen(s) + 1 bytes). Used by the case-insensitive comparison test:
 * deriving it from VANILLA_SHA instead of retyping 64 digits by hand avoids
 * risking a typo that would fail the test for the wrong reason (see the comment
 * at the top of the file on GAPPS_SHA and VANILLA_SHA). */
static void in_maiuscolo(const char *s, char *dest)
{
    size_t i;

    for (i = 0; s[i] != '\0'; i++) {
        dest[i] = (s[i] >= 'a' && s[i] <= 'f') ? (char)(s[i] - 'a' + 'A')
                                                : s[i];
    }
    dest[i] = '\0';
}

/* All four outcomes, including the never-selected entry case. */
static void prova_cosa_manca(void)
{
    VarStato s;
    VarMancante m;
    char vanilla_sha_maiuscola[VAR_SHA256_CIFRE + 1];

    memset(&s, 0, sizeof(s));
    strcpy(s.voci[VAR_VANILLA].file, "qualsiasi-nome.zip");
    strcpy(s.voci[VAR_VANILLA].sha256, VANILLA_SHA);
    s.voci[VAR_VANILLA].byte = 728517282;

    m = var_cosa_manca(&s, VAR_VANILLA, false, false, NULL);
    CHECK(m == VAR_MANCA_IMMAGINE,
          "immagine assente: esito %d invece di VAR_MANCA_IMMAGINE", (int)m);

    m = var_cosa_manca(&s, VAR_VANILLA, true, false, VANILLA_SHA);
    CHECK(m == VAR_MANCA_DATI,
          "immagine giusta senza dati: esito %d invece di VAR_MANCA_DATI",
          (int)m);

    m = var_cosa_manca(&s, VAR_VANILLA, true, true, VANILLA_SHA);
    CHECK(m == VAR_PRONTA,
          "immagine giusta e dati presenti: esito %d invece di VAR_PRONTA",
          (int)m);

    /* Same comparison, but with the hash formatted as certutil outputs it on
     * Windows -- all UPPERCASE -- while the state stores the lowercase one
     * from Waydroid's manifest: must still return VAR_PRONTA, not
     * VAR_IMPRONTA_SBAGLIATA. */
    in_maiuscolo(VANILLA_SHA, vanilla_sha_maiuscola);
    m = var_cosa_manca(&s, VAR_VANILLA, true, true, vanilla_sha_maiuscola);
    CHECK(m == VAR_PRONTA,
          "impronta scritta in maiuscolo (come da certutil): esito %d "
          "invece di VAR_PRONTA", (int)m);

    /* The on-disk file hash is GAPPS: guaranteed different from the one
     * expected for vanilla, regardless of the actual contents of the two
     * archives. */
    m = var_cosa_manca(&s, VAR_VANILLA, true, true, GAPPS_SHA);
    CHECK(m == VAR_IMPRONTA_SBAGLIATA,
          "impronta sbagliata: esito %d invece di VAR_IMPRONTA_SBAGLIATA",
          (int)m);

    /* Never-selected entry: no line in variants.txt for gapps, and indeed no
     * file sits in its place on disk. */
    memset(&s, 0, sizeof(s));
    m = var_cosa_manca(&s, VAR_GAPPS, false, false, NULL);
    CHECK(m == VAR_MANCA_IMMAGINE,
          "voce mai scelta: esito %d invece di VAR_MANCA_IMMAGINE", (int)m);

    /* The subtle case: the entry is still unselected (no expected hash,
     * voce->sha256 is ""), yet a file actually exists on disk.
     * VAR_IMPRONTA_SBAGLIATA is the intended and correct outcome -- a file
     * appearing without anyone selecting that variant is not trustworthy --
     * but until now no CHECK pinned it: a future change could break it
     * unnoticed. */
    m = var_cosa_manca(&s, VAR_GAPPS, true, true, GAPPS_SHA);
    CHECK(m == VAR_IMPRONTA_SBAGLIATA,
          "voce mai scelta con immagine presente sul disco: esito %d "
          "invece di VAR_IMPRONTA_SBAGLIATA", (int)m);
}

static void prova_spazio_necessario(void)
{
    uint64_t n;

    n = var_spazio_necessario(VAR_MANCA_IMMAGINE, 100, 200, 300);
    CHECK(n == 600, "MANCA_IMMAGINE: %llu invece di 600",
          (unsigned long long)n);

    n = var_spazio_necessario(VAR_MANCA_DATI, 100, 200, 300);
    CHECK(n == 300, "MANCA_DATI: %llu invece di 300", (unsigned long long)n);

    n = var_spazio_necessario(VAR_PRONTA, 100, 200, 300);
    CHECK(n == 0, "PRONTA: %llu invece di 0", (unsigned long long)n);

    /* Not spelled out in words in the task, but this is the decision made when
     * writing variants.c (see the comment on VAR_IMPRONTA_SBAGLIATA there): a
     * wrong hash is repaired like a missing image, same space calculation. */
    n = var_spazio_necessario(VAR_IMPRONTA_SBAGLIATA, 100, 200, 300);
    CHECK(n == 600, "IMPRONTA_SBAGLIATA: %llu invece di 600",
          (unsigned long long)n);
}

/* A single complete entry, with the real values from the 20260403 GAPPS
 * manifest (verified facts from .superpowers/sdd/sv-vincoli.md): the fields
 * that matter must come out exact. */
static void prova_manifesto_voce_singola(void)
{
    static const char *json =
        "{\"response\":[{\"datetime\":1775188491,"
        "\"filename\":\"lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"url\":\"https://sourceforge.net/example\",\"version\":\"20.0\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(ok, "una voce sola e completa e' stata rifiutata: %s", errore);
    CHECK(strcmp(voce.file,
                "lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip") == 0,
          "il filename estratto e' \"%s\"", voce.file);
    CHECK(strcmp(voce.sha256, GAPPS_SHA) == 0,
          "lo sha256 estratto e' \"%s\"", voce.sha256);
    CHECK(voce.byte == 1171824911,
          "i byte estratti sono %llu", (unsigned long long)voce.byte);
    CHECK(voce.datetime == 1775188491,
          "il datetime estratto e' %llu", (unsigned long long)voce.datetime);
    CHECK(strcmp(voce.url, "https://sourceforge.net/example") == 0,
          "l'url estratto e' \"%s\"", voce.url);
}

/* Three entries with datetime in SCATTERED order in the text (1700000000, then
 * 1900000000, then 1800000000): the winner must be the one with the highest
 * datetime -- the second in the text, neither first nor last -- or this test
 * would prove nothing about the selection criterion. */
static void prova_manifesto_ordine_sparso(void)
{
    static const char *json =
        "{\"response\":["
        "{\"datetime\":1700000000,\"filename\":\"vecchia.zip\","
        "\"id\":\"" VANILLA_SHA "\",\"romtype\":\"VANILLA\",\"size\":111,"
        "\"url\":\"https://x\",\"version\":\"1\"},"
        "{\"datetime\":1900000000,"
        "\"filename\":\"lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"url\":\"https://y\",\"version\":\"20.0\"},"
        "{\"datetime\":1800000000,\"filename\":\"mediana.zip\","
        "\"id\":\"" VANILLA_SHA "\",\"romtype\":\"VANILLA\",\"size\":222,"
        "\"url\":\"https://z\",\"version\":\"2\"}"
        "]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(ok, "tre voci valide sono state rifiutate: %s", errore);
    CHECK(strcmp(voce.file,
                "lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip") == 0,
          "non e' stata scelta la voce col datetime piu' alto: file e' \"%s\"",
          voce.file);
    CHECK(voce.byte == 1171824911,
          "i byte scelti sono %llu", (unsigned long long)voce.byte);
    CHECK(voce.datetime == 1900000000,
          "il datetime scelto e' %llu invece del piu' alto",
          (unsigned long long)voce.datetime);
}

/* "response":[] is a syntactically valid manifest with no entries to pick: it
 * must return false with an error message, not an empty VarVoce accepted as if
 * it were a valid choice. */
static void prova_manifesto_risposta_vuota(void)
{
    static const char *json = "{\"response\":[]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un manifesto con \"response\":[] e' stato accettato");
    CHECK(errore[0] != '\0', "nessun messaggio d'errore su risposta vuota");
}

/* The required entry fields -- filename, id, size -- must all be present: if
 * even one is missing, the entry (and thus the manifest, which has one entry
 * here) must be rejected, not partially read. */
static void prova_manifesto_campo_mancante(void)
{
    static const char *manca_id =
        "{\"response\":[{\"datetime\":1775188491,"
        "\"filename\":\"file.zip\","
        "\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    static const char *manca_size =
        "{\"response\":[{\"datetime\":1775188491,"
        "\"filename\":\"file.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\","
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    static const char *manca_filename =
        "{\"response\":[{\"datetime\":1775188491,"
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    /* The fourth field this fix adds to the required list: an entry without
     * "url" must fail like the other three, not be accepted with an empty url
     * (see the task). */
    static const char *manca_url =
        "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"version\":\"20.0\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(manca_id, strlen(manca_id), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "una voce senza \"id\" e' stata accettata");

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(manca_size, strlen(manca_size), &voce,
                                   errore, sizeof(errore));
    CHECK(!ok, "una voce senza \"size\" e' stata accettata");

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(manca_filename, strlen(manca_filename),
                                   &voce, errore, sizeof(errore));
    CHECK(!ok, "una voce senza \"filename\" e' stata accettata");

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(manca_url, strlen(manca_url), &voce,
                                   errore, sizeof(errore));
    CHECK(!ok, "una voce senza \"url\" e' stata accettata");
}

/* Symmetric case to prova_leggi_sha256_lunghezza_sbagliata* in variants.c, but
 * on the manifest "id" field: 63 digits and then 65, both derived from
 * GAPPS_SHA to avoid risking a typo that would fail the test for the wrong
 * reason. */
static void prova_manifesto_id_lunghezza_sbagliata(void)
{
    char sha_corta[VAR_SHA256_CIFRE];
    char sha_lunga[VAR_SHA256_CIFRE + 2];
    char json[512];
    VarVoce voce;
    char errore[128];
    bool ok;

    memcpy(sha_corta, GAPPS_SHA, sizeof(sha_corta) - 1);
    sha_corta[sizeof(sha_corta) - 1] = '\0';
    snprintf(json, sizeof(json),
            "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
            "\"id\":\"%s\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
            "\"url\":\"https://x\",\"version\":\"20.0\"}]}",
            sha_corta);
    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un id di 63 cifre e' stato accettato");

    memcpy(sha_lunga, GAPPS_SHA, VAR_SHA256_CIFRE);
    sha_lunga[VAR_SHA256_CIFRE] = '0';
    sha_lunga[VAR_SHA256_CIFRE + 1] = '\0';
    snprintf(json, sizeof(json),
            "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
            "\"id\":\"%s\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
            "\"url\":\"https://x\",\"version\":\"20.0\"}]}",
            sha_lunga);
    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un id di 65 cifre e' stato accettato");
}

/* A "size" field that is not decimal digits -- here a word, as in the
 * symmetric test on var_stato_leggi -- must return false, not zero or garbage
 * bytes. */
static void prova_manifesto_size_non_numerico(void)
{
    static const char *json =
        "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":dodicimila,"
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un campo size non numerico e' stato accettato");
}

/* Review tests on manifesto_numero: stopping at the first non-digit is not
 * enough; what follows must also be checked.
 *
 * "size":1e10 and "size":123.5 stop the decimal-digit scan after "1" and "123"
 * respectively -- "e" and "." are not digits -- but what follows is neither
 * whitespace, comma, nor the closing brace of the object: before the fix this
 * was unchecked, and manifesto_numero returned "1" or "123" as if the field
 * ended there, under-reading a bad size instead of rejecting it (see the task:
 * such a size feeds the free-space calculation and starts a download that will
 * not fit).
 *
 * The third case, a SIGNED size, was already rejected before this fix: "-" is
 * not a digit, the scan yields zero digits, and the existing "len == 0" check
 * rejects before even reaching the new check. It stays here to pin that
 * outcome as well, not only the new one. */
static void prova_manifesto_size_numero_malformato(void)
{
    static const char *notazione_esponenziale =
        "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1e10,"
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    static const char *virgola_decimale =
        "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":123.5,"
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    static const char *con_segno =
        "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":-5,"
        "\"url\":\"https://x\",\"version\":\"20.0\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(notazione_esponenziale,
                                   strlen(notazione_esponenziale), &voce,
                                   errore, sizeof(errore));
    CHECK(!ok,
          "\"size\":1e10 e' stato letto come 1 invece di essere rifiutato");

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(virgola_decimale, strlen(virgola_decimale),
                                   &voce, errore, sizeof(errore));
    CHECK(!ok,
          "\"size\":123.5 e' stato letto come 123 invece di essere rifiutato");

    memset(&voce, 0xAA, sizeof(voce));
    ok = var_manifesto_piu_recente(con_segno, strlen(con_segno), &voce,
                                   errore, sizeof(errore));
    CHECK(!ok, "\"size\":-5 (con segno) e' stato accettato");
}

/* The manifest comes over the network and may stop mid-entry: here "completo"
 * is valid JSON, yet we pass var_manifesto_piu_recente only the slice up to
 * just before "romtype" (including complete "datetime", "filename", and "id")
 * -- before that entry closes with a brace.
 *
 * IMMEDIATELY AFTER taglio, in the SAME memory, the real bytes of
 * "romtype":"GAPPS","size":1171824911,...}]} still sit -- if the
 * implementation read even one byte past n instead of stopping strictly at
 * json + n, it would find that closing brace and a seemingly complete entry,
 * and the test would not catch it. Passing n = taglio proves it does not. */
static void prova_manifesto_troncato(void)
{
    static const char *completo =
        "{\"response\":[{\"datetime\":1775188491,"
        "\"filename\":\"lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"url\":\"https://sourceforge.net/example\",\"version\":\"20.0\"}]}";
    size_t taglio = (size_t)(strstr(completo, "\"romtype\"") - completo);
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(completo, taglio, &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un manifesto troncato a meta' voce e' stato accettato");
    CHECK(errore[0] != '\0', "nessun messaggio d'errore su manifesto troncato");
}

/* A filename longer than VarVoce.file can hold must fail the entry, NOT be
 * truncated to VAR_NOME_MAX - 1 chars: a truncated name would produce a
 * nonexistent URL (see the task). VAR_NOME_MAX 'a' characters without a
 * terminator is already one too many for a VAR_NOME_MAX-byte field including
 * its terminator. */
static void prova_manifesto_filename_troppo_lungo(void)
{
    char filename_lungo[VAR_NOME_MAX + 1];
    char json[VAR_NOME_MAX + 256];
    VarVoce voce;
    char errore[128];
    bool ok;
    size_t i;

    for (i = 0; i < VAR_NOME_MAX; i++) {
        filename_lungo[i] = 'a';
    }
    filename_lungo[VAR_NOME_MAX] = '\0';

    snprintf(json, sizeof(json),
            "{\"response\":[{\"datetime\":1775188491,\"filename\":\"%s\","
            "\"id\":\"%s\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
            "\"url\":\"https://x\",\"version\":\"20.0\"}]}",
            filename_lungo, GAPPS_SHA);

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un filename di %d caratteri e' stato accettato o troncato",
          VAR_NOME_MAX);
    CHECK(errore[0] != '\0', "nessun messaggio d'errore su filename troppo lungo");
}

/* Same principle as the test above, but on the "url" field: an address longer
 * than VarVoce.url can hold must fail the entry, NOT be truncated to
 * VAR_URL_MAX - 1 chars (see the task: "an url longer than the buffer fails
 * instead of truncating, because a truncated address downloads an HTML error
 * and calls it an image"). */
static void prova_manifesto_url_troppo_lungo(void)
{
    char url_lungo[VAR_URL_MAX + 1];
    char json[VAR_URL_MAX + 256];
    VarVoce voce;
    char errore[128];
    bool ok;
    size_t i;

    for (i = 0; i < VAR_URL_MAX; i++) {
        url_lungo[i] = 'a';
    }
    url_lungo[VAR_URL_MAX] = '\0';

    snprintf(json, sizeof(json),
            "{\"response\":[{\"datetime\":1775188491,\"filename\":\"file.zip\","
            "\"id\":\"%s\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
            "\"url\":\"%s\",\"version\":\"20.0\"}]}",
            GAPPS_SHA, url_lungo);

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(!ok, "un url di %d caratteri e' stato accettato o troncato",
          VAR_URL_MAX);
    CHECK(errore[0] != '\0', "nessun messaggio d'errore su url troppo lungo");
}

/* THE MOST IMPORTANT BUG OF THIS ROUND: the real manifest arrives with a space
 * after the colon of every field -- "datetime": 1775188491, not
 * "datetime":1775188491 -- yet every manifest test written so far (including
 * those above, prova_manifesto_voce_singola included) uses hand-written
 * compact JSON without that space. A test built on an imagined format does not
 * test the format that actually arrives: without this test,
 * var_manifesto_piu_recente ALWAYS failed on the real manifest with "voce
 * senza datetime, o datetime non numerico", and the variant selector could not
 * work at all.
 *
 * The text below is copied VERBATIM, spaces included, from an authentic
 * Waydroid manifest excerpt (task sv-5): two GAPPS entries, the newest listed
 * first -- so the test demonstrates both whitespace tolerance and, in passing,
 * that the "highest datetime" criterion does not depend on position in the
 * text. */
static void prova_manifesto_spaziatura_vera(void)
{
    static const char *json =
        "{\"response\": [{\"datetime\": 1775188491, "
        "\"filename\": \"lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip\", "
        "\"id\": \"" GAPPS_SHA "\", "
        "\"romtype\": \"GAPPS\", "
        "\"size\": 1171824911, "
        "\"url\": \"https://sourceforge.net/projects/waydroid/files/images/system/lineage/waydroid_arm64_only/lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip/download\", "
        "\"version\": \"20.0\"}, "
        "{\"datetime\": 1773317846, "
        "\"filename\": \"lineage-20.0-20260312-GAPPS-waydroid_arm64_only-system.zip\", "
        "\"id\": \"49237b8066ab31731b62bd32f3d2ee8d94365508f10214bb5594ce3d9cf37c3f\", "
        "\"romtype\": \"GAPPS\", "
        "\"size\": 1170961501, "
        "\"url\": \"https://sourceforge.net/x\", "
        "\"version\": \"20.0\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(ok, "il manifesto vero, con la sua spaziatura vera, e' stato "
          "rifiutato: %s", errore);
    CHECK(strcmp(voce.file,
                "lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip") == 0,
          "dal manifesto vero e' uscito il file \"%s\"", voce.file);
    CHECK(strcmp(voce.sha256, GAPPS_SHA) == 0,
          "dal manifesto vero e' uscita l'impronta \"%s\"", voce.sha256);
    CHECK(voce.byte == 1171824911,
          "dal manifesto vero sono usciti %llu byte",
          (unsigned long long)voce.byte);
    /* THE FIELD THIS FIX ADDS: the url must be compared character-for-character
     * against the authentic excerpt above, not merely checked "non-empty" --
     * exactly the check that was missing while this field was not read at all
     * (see the task: "verified character-for-character against the real
     * manifest"). */
    CHECK(strcmp(voce.url,
                "https://sourceforge.net/projects/waydroid/files/images/"
                "system/lineage/waydroid_arm64_only/lineage-20.0-20260403-"
                "GAPPS-waydroid_arm64_only-system.zip/download") == 0,
          "dal manifesto vero e' uscito l'url \"%s\"", voce.url);
}

/* EXAGGERATED whitespace -- newlines and tabs between key and value, not just
 * the single space from the real manifest -- to demonstrate that whitespace
 * skipping covers every form JSON allows (space, tab, CR, LF), not just the
 * most common case seen above. */
static void prova_manifesto_spaziatura_esagerata(void)
{
    static const char *json =
        "{\"response\":[{\"datetime\":\n\t1775188491,\"filename\":\t\n"
        "\"esagerato.zip\",\"id\":\r\n\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\","
        "\"size\":\t\t1171824911,\"url\":\"https://x\",\"version\":\"1\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(ok, "una spaziatura esagerata (a capo e tab) e' stata rifiutata: %s",
          errore);
    CHECK(strcmp(voce.file, "esagerato.zip") == 0,
          "il filename estratto con spaziatura esagerata e' \"%s\"",
          voce.file);
    CHECK(strcmp(voce.sha256, GAPPS_SHA) == 0,
          "l'impronta estratta con spaziatura esagerata e' \"%s\"",
          voce.sha256);
    CHECK(voce.byte == 1171824911,
          "i byte estratti con spaziatura esagerata sono %llu",
          (unsigned long long)voce.byte);
}

/* Compact JSON -- with no space after the colon -- is the form used by every
 * test written before this fix (for example prova_manifesto_voce_singola): it
 * must keep working exactly as before. This test puts both forms side by side
 * -- compact here, spaced in the two tests above -- proving the parser handles
 * both, not only the new one that uncovered the bug. */
static void prova_manifesto_json_compatto_continua_a_passare(void)
{
    static const char *json =
        "{\"response\":[{\"datetime\":1775188491,\"filename\":\"compatto.zip\","
        "\"id\":\"" GAPPS_SHA "\",\"romtype\":\"GAPPS\",\"size\":1171824911,"
        "\"url\":\"https://x\",\"version\":\"1\"}]}";
    VarVoce voce;
    char errore[128];
    bool ok;

    memset(&voce, 0xAA, sizeof(voce));
    errore[0] = '\0';
    ok = var_manifesto_piu_recente(json, strlen(json), &voce, errore,
                                   sizeof(errore));
    CHECK(ok, "il JSON compatto, senza spazi, e' stato rifiutato: %s", errore);
    CHECK(strcmp(voce.file, "compatto.zip") == 0,
          "il filename estratto dal JSON compatto e' \"%s\"", voce.file);
    CHECK(strcmp(voce.sha256, GAPPS_SHA) == 0,
          "l'impronta estratta dal JSON compatto e' \"%s\"", voce.sha256);
    CHECK(voce.byte == 1171824911,
          "i byte estratti dal JSON compatto sono %llu",
          (unsigned long long)voce.byte);
}

static void prova_config_migra_duplicati_e_conserva_le_altre_righe(void)
{
    char fuori[256];
    const char *testo = "# variante=gapps\nwidth=800\nvariant=vanilla\n"
                        " variante = gapps\nvariant = vanilla\nheight=1280\n";
    const char *atteso = "# variante=gapps\nwidth=800\nvariant=gapps\n"
                        "height=1280\n";

    CHECK(var_config_riscrivi(testo, VAR_GAPPS, fuori, sizeof(fuori)) ==
          strlen(atteso), "lunghezza della configurazione migrata");
    CHECK(!strcmp(fuori, atteso), "chiave unica e valori estranei conservati");
    CHECK(var_config_riscrivi(fuori, VAR_VANILLA, fuori + 128, 128) > 0,
          "si puo' tornare alla vanilla");
    CHECK(strstr(fuori + 128, "variant=vanilla\n") != NULL,
          "ritorno alla chiave canonica vanilla");
}

static void prova_config_newline_e_limiti_del_buffer(void)
{
    char fuori[128];
    const char *atteso = "audio=on\nvariant=gapps\n";

    CHECK(var_config_riscrivi("audio=on", VAR_GAPPS, fuori, sizeof(fuori)) ==
          strlen(atteso), "aggiunta dopo riga senza newline");
    CHECK(!strcmp(fuori, atteso), "la nuova chiave non si incolla ad audio");
    CHECK(var_config_riscrivi("", VAR_GAPPS, fuori,
          strlen("variant=gapps\n") + 1) > 0, "buffer esatto con NUL");
    CHECK(var_config_riscrivi("", VAR_GAPPS, fuori,
          strlen("variant=gapps\n")) == 0, "senza spazio per NUL non si salva");
    CHECK(var_config_riscrivi(NULL, VAR_GAPPS, fuori, sizeof(fuori)) == 0,
          "testo NULL rifiutato");
    CHECK(var_config_riscrivi("", VAR_GAPPS, NULL, sizeof(fuori)) == 0,
          "destinazione NULL rifiutata");
    CHECK(var_config_riscrivi("variant_extra=1\n", VAR_GAPPS,
          fuori, sizeof(fuori)) > 0, "chiave con prefisso simile conservata");
    CHECK(!strcmp(fuori, "variant_extra=1\nvariant=gapps\n"),
          "solo le due chiavi esatte identificano la selezione");
}

int main(void)
{
    prova_testo_e_da_testo();
    prova_percorsi();
    prova_leggi_file_assente();
    prova_leggi_entrambe_le_voci();
    prova_leggi_una_sola_voce();
    prova_leggi_riga_malformata();
    prova_leggi_sha256_lunghezza_sbagliata();
    prova_leggi_sha256_lunghezza_sbagliata_lunga();
    prova_leggi_byte_non_numerici();
    prova_leggi_byte_overflow();
    prova_leggi_campo_extra();
    prova_scrivi_e_rileggi();
    prova_vendor_riga();
    prova_vendor_build_avviso();
    prova_cosa_manca();
    prova_spazio_necessario();
    prova_manifesto_voce_singola();
    prova_manifesto_ordine_sparso();
    prova_manifesto_risposta_vuota();
    prova_manifesto_campo_mancante();
    prova_manifesto_id_lunghezza_sbagliata();
    prova_manifesto_size_non_numerico();
    prova_manifesto_size_numero_malformato();
    prova_manifesto_troncato();
    prova_manifesto_filename_troppo_lungo();
    prova_manifesto_url_troppo_lungo();
    prova_manifesto_spaziatura_vera();
    prova_manifesto_spaziatura_esagerata();
    prova_manifesto_json_compatto_continua_a_passare();
    prova_config_migra_duplicati_e_conserva_le_altre_righe();
    prova_config_newline_e_limiti_del_buffer();

    printf("test-varianti: %d su %d passati\n", passati, passati + falliti);
    return falliti ? 1 : 0;
}
