/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-config.c -- compiles standalone. Writes temporary files in the current
 * directory and removes them. */
#include <stdio.h>
#include <string.h>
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

static void scrivi(const char *nome, const char *contenuto)
{
    FILE *f = fopen(nome, "wb");
    if (f) {
        fputs(contenuto, f);
        fclose(f);
    }
}

static void i_default_sono_quelli_della_spec(void)
{
    Config c;

    config_default(&c);
    CHECK(c.vcpu == 6);
    CHECK(c.memoria == 6144);
    CHECK(c.larghezza == 1280);
    CHECK(c.altezza == 800);
    CHECK(c.riprove == 3);
    CHECK(c.porta_adb == 15555);
    CHECK(c.porta_appunti == 15556);
    CHECK(strcmp(c.gl, "wgl") == 0);
    /* Since 2026-08-01 audio is enabled by default: the guest kernel has
     * virtio-snd built in, so /dev/snd exists and the chain to Windows is
     * proven. A muted emulator surprises anyone opening a video. */
    CHECK(c.audio == true);
}

static void un_file_mancante_lascia_i_default(void)
{
    Config c;

    config_default(&c);
    config_carica(&c, "questo-file-non-esiste.txt");
    CHECK(c.vcpu == 6);
    CHECK(c.porta_adb == 15555);
}

static void un_file_parziale_completa_col_default(void)
{
    Config c;

    scrivi("prova-parziale.txt", "vcpu=8\n");
    config_default(&c);
    config_carica(&c, "prova-parziale.txt");
    CHECK(c.vcpu == 8);
    CHECK(c.memoria == 6144);
    remove("prova-parziale.txt");
}

static void commenti_spazi_e_righe_vuote_non_disturbano(void)
{
    Config c;

    scrivi("prova-commenti.txt",
           "# un commento\n"
           "\n"
           "  memory = 8192  \n"
           "gl=angle\n"
           "audio=on\n");
    config_default(&c);
    config_carica(&c, "prova-commenti.txt");
    CHECK(c.memoria == 8192);
    CHECK(strcmp(c.gl, "angle") == 0);
    CHECK(c.audio == true);
    remove("prova-commenti.txt");
}

static void un_valore_fuori_intervallo_resta_al_default(void)
{
    Config c;

    scrivi("prova-fuori.txt", "vcpu=999\nmemory=-5\nwidth=0\n");
    config_default(&c);
    config_carica(&c, "prova-fuori.txt");
    CHECK(c.vcpu == 6);
    CHECK(c.memoria == 6144);
    CHECK(c.larghezza == 1280);
    remove("prova-fuori.txt");
}

static void la_porta_nell_intervallo_degli_emulatori_e_rifiutata(void)
{
    Config c;

    /* adb scans 5554-5585 to discover emulators and would mistake our port for
     * one, leaving everything offline. The bug is measured and intermittent,
     * so configuration must disallow it. */
    scrivi("prova-porta.txt", "adb_port=5555\n");
    config_default(&c);
    config_carica(&c, "prova-porta.txt");
    CHECK(c.porta_adb == 15555);
    remove("prova-porta.txt");

    /* THE TWO EXACT BOUNDARIES, not just the middle of the range: this is the
     * process lesson this project learned with 5555 (a middle value that would
     * have passed even with an off-by-one boundary in "p >= 5554 && p <= 5585").
     * A test that does not touch the boundaries is not a boundary test. */
    scrivi("prova-porta-min.txt", "adb_port=5554\n");
    config_default(&c);
    config_carica(&c, "prova-porta-min.txt");
    CHECK(c.porta_adb == 15555);
    remove("prova-porta-min.txt");

    scrivi("prova-porta-max.txt", "adb_port=5585\n");
    config_default(&c);
    config_carica(&c, "prova-porta-max.txt");
    CHECK(c.porta_adb == 15555);
    remove("prova-porta-max.txt");

    scrivi("prova-porta2.txt", "adb_port=15600\n");
    config_default(&c);
    config_carica(&c, "prova-porta2.txt");
    CHECK(c.porta_adb == 15600);
    remove("prova-porta2.txt");
}

/* porta_appunti has THREE ways to be rejected, and they are three separate
 * checks because they have three distinct causes: general range, the range adb
 * scans, and collision with porta_adb. A rejection does not stop startup: the
 * value is ignored and the default stays. */
static void la_porta_degli_appunti_ha_tre_rifiuti(void)
{
    Config c;

    /* A good value passes: without this case the checks below would also pass
     * for a key that is never read at all. */
    scrivi("prova-ap-buona.txt", "clipboard_port=16000\n");
    config_default(&c);
    config_carica(&c, "prova-ap-buona.txt");
    CHECK(c.porta_appunti == 16000);
    remove("prova-ap-buona.txt");

    /* REJECTION 1: outside 1024..65535. Exact boundaries, not a middle value:
     * same lesson already learned on adb_port=5555. */
    scrivi("prova-ap-min.txt", "clipboard_port=1024\n");
    config_default(&c);
    config_carica(&c, "prova-ap-min.txt");
    CHECK(c.porta_appunti == 1024);
    remove("prova-ap-min.txt");

    scrivi("prova-ap-max.txt", "clipboard_port=65535\n");
    config_default(&c);
    config_carica(&c, "prova-ap-max.txt");
    CHECK(c.porta_appunti == 65535);
    remove("prova-ap-max.txt");

    scrivi("prova-ap-sotto.txt", "clipboard_port=1023\n");
    config_default(&c);
    config_carica(&c, "prova-ap-sotto.txt");
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-sotto.txt");

    scrivi("prova-ap-sopra.txt", "clipboard_port=65536\n");
    config_default(&c);
    config_carica(&c, "prova-ap-sopra.txt");
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-sopra.txt");

    /* REJECTION 2: inside 5554..5585, which adb scans in pairs to discover
     * emulators. It is not adb's port, but it is a port adb will probe anyway,
     * and an adb connection on this channel would send bytes that are not
     * frames. Both exact boundaries plus a middle value. */
    scrivi("prova-ap-adbmin.txt", "clipboard_port=5554\n");
    config_default(&c);
    config_carica(&c, "prova-ap-adbmin.txt");
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-adbmin.txt");

    scrivi("prova-ap-adbmed.txt", "clipboard_port=5555\n");
    config_default(&c);
    config_carica(&c, "prova-ap-adbmed.txt");
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-adbmed.txt");

    scrivi("prova-ap-adbmax.txt", "clipboard_port=5585\n");
    config_default(&c);
    config_carica(&c, "prova-ap-adbmax.txt");
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-adbmax.txt");

    /* REJECTION 3: equal to porta_adb. Two servers cannot both listen on the
     * same port. */
    scrivi("prova-ap-uguale.txt", "adb_port=16000\nclipboard_port=16000\n");
    config_default(&c);
    config_carica(&c, "prova-ap-uguale.txt");
    CHECK(c.porta_adb == 16000);
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-uguale.txt");

    /* SAME CASE WITH SWAPPED LINES, and the test that matters most of this
     * trio: if the comparison ran while reading the line, porta_adb would
     * still hold its default here and the collision would go unnoticed -- two
     * equal ports, with only a bind error that fails to name the cause. */
    scrivi("prova-ap-uguale2.txt", "clipboard_port=16000\nadb_port=16000\n");
    config_default(&c);
    config_carica(&c, "prova-ap-uguale2.txt");
    CHECK(c.porta_adb == 16000);
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-uguale2.txt");

    /* And the symmetric case that is NOT a collision: porta_adb moved to a
     * different value lets the clipboard default through. */
    scrivi("prova-ap-diversa.txt", "adb_port=16000\n");
    config_default(&c);
    config_carica(&c, "prova-ap-diversa.txt");
    CHECK(c.porta_appunti == 15556);
    remove("prova-ap-diversa.txt");
}

static void un_gl_sconosciuto_resta_al_default(void)
{
    Config c;

    scrivi("prova-gl.txt", "gl=vulkan\n");
    config_default(&c);
    config_carica(&c, "prova-gl.txt");
    CHECK(strcmp(c.gl, "wgl") == 0);
    remove("prova-gl.txt");
}

static void la_scala_guest_e_no_di_default_e_vuole_si_o_no(void)
{
    Config c;

    /* The (code) default is "no" because with "yes" the guest would draw 4x
     * the pixels on this machine. The cost IS measured (table in the key
     * comment in runtime/bin/config.txt and in qemu/PRESTAZIONI.md): GPU
     * median rises from 4 ms at 1280x800 to 7 ms at 2560x1600@60. A default
     * that costs without anyone asking is worse than one fewer key, even
     * knowing its price. */
    config_default(&c);
    CHECK(c.scala_guest == false);

    scrivi("prova-scala-si.txt", "guest_scale=yes\n");
    config_default(&c);
    config_carica(&c, "prova-scala-si.txt");
    CHECK(c.scala_guest == true);
    remove("prova-scala-si.txt");

    scrivi("prova-scala-no.txt", "guest_scale=no\n");
    config_default(&c);
    config_carica(&c, "prova-scala-no.txt");
    CHECK(c.scala_guest == false);
    remove("prova-scala-no.txt");

    /* An unreadable value must NOT enable the key: enabling it by mistake
     * would quadruple the pixels the guest draws, at a cost nobody measured.
     * The reason goes to the log, as with every other key. */
    scrivi("prova-scala-forse.txt", "guest_scale=forse\n");
    config_default(&c);
    config_carica(&c, "prova-scala-forse.txt");
    CHECK(c.scala_guest == false);
    remove("prova-scala-forse.txt");
}

/* hz: 0 = automatic (winq reads GetDeviceCaps(VREFRESH), today's behavior), or
 * 24..240. THE TWO EXACT BOUNDARIES, not just a middle value: same lesson as
 * adb_port=5555 (a middle value would pass even with an off-by-one boundary). */
static void la_hz_e_zero_di_default_e_vuole_0_o_24_240(void)
{
    Config c;

    config_default(&c);
    CHECK(c.hz == 0);

    scrivi("prova-hz-zero.txt", "hz=0\n");
    /* Seeded to a nonzero value on purpose: if intero_o_zero rejected zero
     * instead of accepting it, c.hz would stay 120 and this CHECK would truly
     * fail. Without this seed the field would already be 0 from config_default
     * above, and the test would pass even with zero rejected. */
    c.hz = 120;
    config_carica(&c, "prova-hz-zero.txt");
    CHECK(c.hz == 0);
    remove("prova-hz-zero.txt");

    scrivi("prova-hz-120.txt", "hz=120\n");
    config_default(&c);
    config_carica(&c, "prova-hz-120.txt");
    CHECK(c.hz == 120);
    remove("prova-hz-120.txt");

    scrivi("prova-hz-min.txt", "hz=24\n");
    config_default(&c);
    config_carica(&c, "prova-hz-min.txt");
    CHECK(c.hz == 24);
    remove("prova-hz-min.txt");

    scrivi("prova-hz-max.txt", "hz=240\n");
    config_default(&c);
    config_carica(&c, "prova-hz-max.txt");
    CHECK(c.hz == 240);
    remove("prova-hz-max.txt");

    scrivi("prova-hz-sotto.txt", "hz=23\n");
    config_default(&c);
    config_carica(&c, "prova-hz-sotto.txt");
    CHECK(c.hz == 0);
    remove("prova-hz-sotto.txt");

    scrivi("prova-hz-sopra.txt", "hz=241\n");
    config_default(&c);
    config_carica(&c, "prova-hz-sopra.txt");
    CHECK(c.hz == 0);
    remove("prova-hz-sopra.txt");
}

/* density: 0 = leave untouched (today's behavior), or 120..640. Same exact
 * boundaries as the test above, for the same reason. */
static void la_densita_e_zero_di_default_e_vuole_0_o_120_640(void)
{
    Config c;

    config_default(&c);
    CHECK(c.densita == 0);

    scrivi("prova-densita-zero.txt", "density=0\n");
    /* Same seed as the twin hz test, and for the same reason: without a
     * nonzero value before loading, an intero_o_zero rejecting zero would
     * leave c.densita at 0 (from config_default above) and the CHECK would
     * pass anyway. */
    c.densita = 300;
    config_carica(&c, "prova-densita-zero.txt");
    CHECK(c.densita == 0);
    remove("prova-densita-zero.txt");

    scrivi("prova-densita-426.txt", "density=426\n");
    config_default(&c);
    config_carica(&c, "prova-densita-426.txt");
    CHECK(c.densita == 426);
    remove("prova-densita-426.txt");

    scrivi("prova-densita-min.txt", "density=120\n");
    config_default(&c);
    config_carica(&c, "prova-densita-min.txt");
    CHECK(c.densita == 120);
    remove("prova-densita-min.txt");

    scrivi("prova-densita-max.txt", "density=640\n");
    config_default(&c);
    config_carica(&c, "prova-densita-max.txt");
    CHECK(c.densita == 640);
    remove("prova-densita-max.txt");

    scrivi("prova-densita-sotto.txt", "density=119\n");
    config_default(&c);
    config_carica(&c, "prova-densita-sotto.txt");
    CHECK(c.densita == 0);
    remove("prova-densita-sotto.txt");

    scrivi("prova-densita-sopra.txt", "density=641\n");
    config_default(&c);
    config_carica(&c, "prova-densita-sopra.txt");
    CHECK(c.densita == 0);
    remove("prova-densita-sopra.txt");
}

/* variant: vanilla by default. An unknown word or missing key does not stop
 * startup: it stays vanilla, and config_carica logs it (see the comment there
 * for why -- failing startup over a typo in a config file would be worse than
 * the bug). */
static void la_variante_e_vanilla_di_default_e_vuole_vanilla_o_gapps(void)
{
    Config c;

    config_default(&c);
    CHECK(c.variante == VAR_VANILLA);

    scrivi("prova-variante-gapps.txt", "variant=gapps\n");
    config_default(&c);
    config_carica(&c, "prova-variante-gapps.txt");
    CHECK(c.variante == VAR_GAPPS);
    remove("prova-variante-gapps.txt");

    /* Seeded to GAPPS on purpose, like hz and density above: without this seed
     * the config_default value would mask a broken var_da_testo("vanilla", ...). */
    scrivi("prova-variante-vanilla.txt", "variant=vanilla\n");
    config_default(&c);
    c.variante = VAR_GAPPS;
    config_carica(&c, "prova-variante-vanilla.txt");
    CHECK(c.variante == VAR_VANILLA);
    remove("prova-variante-vanilla.txt");

    /* An unknown word is not fatal: stay at the default value. */
    scrivi("prova-variante-sconosciuta.txt", "variant=pippo\n");
    config_default(&c);
    config_carica(&c, "prova-variante-sconosciuta.txt");
    CHECK(c.variante == VAR_VANILLA);
    remove("prova-variante-sconosciuta.txt");

    /* A missing key leaves the default, like every other key. */
    config_default(&c);
    config_carica(&c, "questo-file-non-esiste.txt");
    CHECK(c.variante == VAR_VANILLA);
}

static void la_variante_salvata_si_rilegge_dopo_il_riavvio(void)
{
    char testo[256];
    Config c;

    CHECK(var_config_riscrivi("width=800\nvariant=vanilla\nvariante=gapps\n",
                             VAR_GAPPS, testo, sizeof(testo)) > 0);
    scrivi("prova-variante-migrata.txt", testo);
    config_default(&c);
    config_carica(&c, "prova-variante-migrata.txt");
    CHECK(c.variante == VAR_GAPPS);
    CHECK(c.larghezza == 800);
    CHECK(strstr(testo, "variante=") == NULL);
    remove("prova-variante-migrata.txt");
}

static void la_frequenza_batteria_preserva_le_scelte_esistenti(void)
{
    Config c;

    config_default(&c);
    CHECK(c.hz_batteria == 0);
    CHECK(config_hz_effettivi(&c, true) == 0);
    scrivi("prova-battery-hz.txt", "hz=120\nbattery_hz=60\n");
    config_carica(&c, "prova-battery-hz.txt");
    CHECK(c.hz_batteria == 60);
    CHECK(config_hz_effettivi(&c, true) == 60);
    CHECK(config_hz_effettivi(&c, false) == 120);
    c.hz = 30;
    CHECK(config_hz_effettivi(&c, true) == 30);
    c.hz = 0;
    CHECK(config_hz_effettivi(&c, true) == 60);
    CHECK(config_hz_effettivi(&c, false) == 0);
    scrivi("prova-battery-hz.txt", "battery_hz=23\nbattery_hz=241\nbattery_hz=no\n");
    config_carica(&c, "prova-battery-hz.txt");
    CHECK(c.hz_batteria == 60);
    scrivi("prova-battery-hz.txt", "battery_hz=0\n");
    config_carica(&c, "prova-battery-hz.txt");
    c.hz = 120;
    CHECK(config_hz_effettivi(&c, true) == 120);
    remove("prova-battery-hz.txt");
}

int main(void)
{
    registro_apri();
    i_default_sono_quelli_della_spec();
    un_file_mancante_lascia_i_default();
    un_file_parziale_completa_col_default();
    commenti_spazi_e_righe_vuote_non_disturbano();
    un_valore_fuori_intervallo_resta_al_default();
    la_porta_nell_intervallo_degli_emulatori_e_rifiutata();
    la_porta_degli_appunti_ha_tre_rifiuti();
    un_gl_sconosciuto_resta_al_default();
    la_scala_guest_e_no_di_default_e_vuole_si_o_no();
    la_hz_e_zero_di_default_e_vuole_0_o_24_240();
    la_frequenza_batteria_preserva_le_scelte_esistenti();
    la_densita_e_zero_di_default_e_vuole_0_o_120_640();
    la_variante_e_vanilla_di_default_e_vuole_vanilla_o_gapps();
    la_variante_salvata_si_rilegge_dopo_il_riavvio();
    registro_chiudi();

    printf("test-config: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
