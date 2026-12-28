/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* config.c -- the configuration file.
 *
 * WHY IT NEVER FAILS. A config file that blocks startup is a file nobody
 * edits: on the first typo the user goes back to the script and never tries
 * again. Start from defaults, apply what parses, and log every ignored line
 * WITH THE REASON -- "porta_adb=5555 ignored: 5554-5585 is the range adb scans
 * to discover emulators", not "invalid value". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shell.h"

void config_default(Config *c)
{
    c->vcpu = 6;
    c->memoria = 6144;
    c->larghezza = 1280;
    c->altezza = 800;
    c->riprove = 3;
    c->porta_adb = 15555;
    /* One port above adb's, and still far from 5554..5585: this is the shared
     * clipboard channel port, which the shell listens on at 127.0.0.1 and the
     * guest app calls as 10.0.2.2. */
    c->porta_appunti = 15556;
    strcpy(c->gl, "wgl");
    /* No wait since 13/08/2026, see the field comment in shell.h for why:
     * 257 us per context switch with the wait vs. 26-29 without, measured. */
    c->gl_attesa_flush = false;
    /* On since 01/08/2026: the guest kernel has virtio-snd built in, so
     * /dev/snd exists and the HAL opens it. It used to be off because nothing
     * opened the device. */
    c->audio = true;
    c->scala_guest = false;
    c->hz = 0;
    c->hz_batteria = 0;
    c->densita = 0;
    c->variante = VAR_VANILLA;
}

int config_hz_effettivi(const Config *c, bool batteria)
{
    if (batteria && c->hz_batteria > 0 &&
        (c->hz == 0 || c->hz_batteria < c->hz)) {
        return c->hz_batteria;
    }
    return c->hz;
}

/* Trims leading and trailing whitespace in place. */
static char *pota(char *s)
{
    char *fine;

    while (*s == ' ' || *s == '\t') {
        s++;
    }
    fine = s + strlen(s);
    while (fine > s && (fine[-1] == ' ' || fine[-1] == '\t' ||
                        fine[-1] == '\r' || fine[-1] == '\n')) {
        fine--;
    }
    *fine = '\0';
    return s;
}

/* Outcome of parsing alone (parse + range check), without logging: intero()
 * and intero_o_zero() want different messages for the same error (the second
 * must name the special zero), so each caller keeps its message. The shared
 * part -- strtol, trailing-char check, range comparison -- lives here once:
 * previously intero_o_zero copied these three lines, so a future change only
 * in intero() (e.g., an overflow check) would not propagate to the other. */
typedef enum {
    INTERO_OK,
    INTERO_NON_NUMERICO,
    INTERO_FUORI_INTERVALLO
} EsitoIntero;

static EsitoIntero interpreta_intero(const char *v, int min, int max, long *n)
{
    char *resto = NULL;

    *n = strtol(v, &resto, 10);
    if (resto == v || (resto && *resto)) {
        return INTERO_NON_NUMERICO;
    }
    if (*n < min || *n > max) {
        return INTERO_FUORI_INTERVALLO;
    }
    return INTERO_OK;
}

static bool intero(const char *v, int min, int max, int *dove,
                   const char *chiave)
{
    long n;

    switch (interpreta_intero(v, min, max, &n)) {
    case INTERO_NON_NUMERICO:
        registro_riga(REG_GUSCIO, "config: %s=%s ignored, not a "
                                  "number. Staying at %d.", chiave, v, *dove);
        return false;
    case INTERO_FUORI_INTERVALLO:
        registro_riga(REG_GUSCIO, "config: %s=%ld ignored, outside "
                                  "the range %d..%d. Staying at %d.",
                      chiave, n, min, max, *dove);
        return false;
    case INTERO_OK:
    default:
        *dove = (int)n;
        return true;
    }
}

/* Like intero(), but for keys with a special value (0) outside the main range:
 * hz (0 = automatic, or 24..240) and densita (0 = unchanged, or 120..640) have
 * the same shape. Delegates the shared parse and range check to
 * interpreta_intero(): this function's only job is treating zero as valid on
 * its own, and saying so in the rejection message. */
static bool intero_o_zero(const char *v, int min, int max, int *dove,
                          const char *chiave, const char *zero_significa)
{
    long n;
    EsitoIntero esito = interpreta_intero(v, min, max, &n);

    if (esito == INTERO_NON_NUMERICO) {
        registro_riga(REG_GUSCIO, "config: %s=%s ignored, not a "
                                  "number. Staying at %d.", chiave, v, *dove);
        return false;
    }
    /* Zero is a valid value by itself, whatever the full range says (it starts
     * at a positive minimum): recognize it BEFORE checking
     * INTERO_FUORI_INTERVALLO, or a min > 0 would reject it. */
    if (n == 0) {
        *dove = 0;
        return true;
    }
    if (esito == INTERO_FUORI_INTERVALLO) {
        registro_riga(REG_GUSCIO, "config: %s=%ld ignored, outside "
                                  "either 0 (%s) or the range %d..%d. "
                                  "Staying at %d.", chiave, n, zero_significa, min,
                      max, *dove);
        return false;
    }
    *dove = (int)n;
    return true;
}

void config_carica(Config *c, const char *percorso)
{
    FILE *f = fopen(percorso, "rb");
    char riga[512];
    int numero = 0;
    /* PORTA_APPUNTI IS NOT APPLIED INSIDE THE LOOP, and that is not gratuitous
     * complexity: one of its three rejections is "same as porta_adb", and
     * inside the loop that check would use the porta_adb seen so far -- so the
     * outcome would depend on the ORDER of the two lines in the file. With
     *     porta_appunti=16000
     *     porta_adb=16000
     * an immediate check would accept both (porta_adb is still 15555 then) and
     * both ports would end up equal with no warning: the clipboard server would
     * fail to listen, leaving a WSAEADDRINUSE that does not name the cause.
     * Hold the parsed value aside and decide after the loop, when porta_adb is
     * final. -1 = the key was absent. */
    int appunti_letto = -1;

    if (!f) {
        registro_riga(REG_GUSCIO, "config: %s is not there, using the "
                                  "defaults.", percorso);
        return;
    }

    while (fgets(riga, sizeof(riga), f)) {
        char *chiave, *valore, *uguale;

        numero++;
        chiave = pota(riga);
        if (!*chiave || *chiave == '#') {
            continue;
        }
        uguale = strchr(chiave, '=');
        if (!uguale) {
            registro_riga(REG_GUSCIO, "config: line %d ignored, missing "
                                      "the equals sign: %s", numero, chiave);
            continue;
        }
        *uguale = '\0';
        chiave = pota(chiave);
        valore = pota(uguale + 1);

        if (!strcmp(chiave, "vcpu")) {
            intero(valore, 1, 64, &c->vcpu, "vcpu");
        } else if (!strcmp(chiave, "memory")) {
            intero(valore, 1024, 65536, &c->memoria, "memory");
        } else if (!strcmp(chiave, "width")) {
            intero(valore, 320, 8192, &c->larghezza, "width");
        } else if (!strcmp(chiave, "height")) {
            intero(valore, 320, 8192, &c->altezza, "height");
        } else if (!strcmp(chiave, "retries")) {
            intero(valore, 1, 10, &c->riprove, "retries");
        } else if (!strcmp(chiave, "adb_port")) {
            int p = c->porta_adb;

            if (intero(valore, 1024, 65535, &p, "adb_port")) {
                /* MEASURED: adb scans 5554-5585 in pairs to discover
                 * emulators. With our port in that range adb mistakes it for
                 * an emulator, invents an "emulator-5554" entry, and leaves
                 * BOTH it and ours OFFLINE -- even while adbd runs fine inside
                 * the guest. The fault is intermittent because it depends on
                 * timing: it worked for hours and then stopped. */
                if (p >= 5554 && p <= 5585) {
                    registro_riga(REG_GUSCIO, "config: adb_port=%d "
                                  "ignored -- 5554-5585 is the range adb "
                                  "scans to discover emulators, and it "
                                  "would leave everything offline. Staying at %d.",
                                  p, c->porta_adb);
                } else {
                    c->porta_adb = p;
                }
            }
        } else if (!strcmp(chiave, "clipboard_port")) {
            int p = c->porta_appunti;

            /* Only the general range is checked here: the other two rejections
             * live after the loop, see appunti_letto's declaration for why. */
            if (intero(valore, 1024, 65535, &p, "clipboard_port")) {
                appunti_letto = p;
            }
        } else if (!strcmp(chiave, "gl")) {
            if (!strcmp(valore, "wgl") || !strcmp(valore, "angle")) {
                strcpy(c->gl, valore);
            } else {
                registro_riga(REG_GUSCIO, "config: gl=%s ignored, the "
                              "values are wgl or angle. Staying at %s.",
                              valore, c->gl);
            }
        } else if (!strcmp(chiave, "audio")) {
            if (!strcmp(valore, "on")) {
                c->audio = true;
            } else if (!strcmp(valore, "off")) {
                c->audio = false;
            } else {
                registro_riga(REG_GUSCIO, "config: audio=%s ignored, the "
                              "values are on or off. Staying at %s.",
                              valore, c->audio ? "on" : "off");
            }
        } else if (!strcmp(chiave, "gl_flush_wait")) {
            if (!strcmp(valore, "yes")) {
                c->gl_attesa_flush = true;
            } else if (!strcmp(valore, "no")) {
                c->gl_attesa_flush = false;
            } else {
                registro_riga(REG_GUSCIO, "config: gl_flush_wait=%s "
                              "ignored, the values are yes or no. Staying at %s.",
                              valore, c->gl_attesa_flush ? "yes" : "no");
            }
        } else if (!strcmp(chiave, "guest_scale")) {
            if (!strcmp(valore, "yes")) {
                c->scala_guest = true;
            } else if (!strcmp(valore, "no")) {
                c->scala_guest = false;
            } else {
                registro_riga(REG_GUSCIO, "config: guest_scale=%s "
                              "ignored, the values are yes or no. Staying at %s.",
                              valore, c->scala_guest ? "yes" : "no");
            }
        } else if (!strcmp(chiave, VAR_CONFIG_CHIAVE)) {
            VarNome v;
            if (var_da_testo(valore, &v)) {
                c->variante = v;
            } else {
                /* Not fatal: boot vanilla and say so. Stopping the emulator
                 * over a misspelled word in a config file would be worse than
                 * the defect. */
                registro_riga(REG_GUSCIO,
                              "config: unknown variant \"%s\", "
                              "using vanilla", valore);
            }
        } else if (!strcmp(chiave, "hz")) {
            intero_o_zero(valore, 24, 240, &c->hz, "hz", "automatic");
        } else if (!strcmp(chiave, "battery_hz")) {
            intero_o_zero(valore, 24, 240, &c->hz_batteria, "battery_hz",
                          "use the regular refresh setting");
        } else if (!strcmp(chiave, "density")) {
            intero_o_zero(valore, 120, 640, &c->densita, "density",
                          "leave guest density unchanged");
        } else {
            registro_riga(REG_GUSCIO, "config: unknown key '%s' "
                                      "on line %d, ignored.", chiave, numero);
        }
    }
    fclose(f);

    /* --- the two porta_appunti rejections that depend on the rest of the file --- */
    if (appunti_letto >= 0) {
        if (appunti_letto >= 5554 && appunti_letto <= 5585) {
            /* Same range forbidden for porta_adb, and for the same MEASURED
             * reason: adb scans it in pairs to discover emulators. It is not
             * our adb port, but adb will still probe it, and an adb connection
             * on the clipboard channel would send non-frame bytes -- the
             * server would close and reopen with nothing saying why. */
            registro_riga(REG_GUSCIO, "config: clipboard_port=%d "
                          "ignored -- 5554-5585 is the range adb scans "
                          "to discover emulators (see adb_port). "
                          "Staying at %d.", appunti_letto, c->porta_appunti);
        } else if (appunti_letto == c->porta_adb) {
            registro_riga(REG_GUSCIO, "config: clipboard_port=%d "
                          "ignored, it is the same as adb_port: two servers "
                          "cannot listen on one port. "
                          "Staying at %d.", appunti_letto, c->porta_appunti);
        } else {
            c->porta_appunti = appunti_letto;
        }
    }
    /* Reached only one way: setting porta_adb to porta_appunti's default value
     * without specifying porta_appunti. Neither value was rejected -- both are
     * valid -- but the clipboard server will fail to bind a port QEMU already
     * uses, and without this line the only trace would be a bind error that
     * does not name the cause. */
    if (c->porta_appunti == c->porta_adb) {
        registro_riga(REG_GUSCIO, "config: adb_port and clipboard_port "
                      "are the same (%d): the clipboard server will not be "
                      "able to listen. Give clipboard_port a different "
                      "value.", c->porta_appunti);
    }
}
