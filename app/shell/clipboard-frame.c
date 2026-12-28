/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* clipboard-frame.c -- clipboard wire frame format and echo guard.
 *
 * See clipboard-frame.h for why this module exists and the properties it
 * enforces. Only the how lives here.
 *
 * FOUR INCLUDES AND NO MORE, all from the standard library. Not a style
 * preference: it is why this file compiles standalone in test-shell.sh, and
 * why byte order and frame boundaries are tested without starting an emulator.
 * The first #include of windows.h written here disables that test.
 *
 * NO LOGGING. Errors here are communicated through the return value, not a line
 * written somewhere: the caller knows its context -- server thread, window
 * thread -- and knows where to report it. Calling the log from here would also
 * pull in three modules and kill this file's purity. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "clipboard-frame.h"

size_t ap_trama_componi(const char *testo, size_t n, unsigned char *dest, size_t max)
{
    if (dest == NULL || (testo == NULL && n > 0)) {
        return 0;
    }
    if (n > (size_t)AP_TETTO_BYTE) {
        return 0;
    }

    /* Written this way rather than "AP_TRAMA_INTESTAZIONE + n > max": that sum
     * would silently overflow with n near SIZE_MAX, and the comparison would
     * say yes right when it must say no. The cap above already makes that
     * value impossible, but the check must not depend on the order of the two
     * ifs. */
    if (max < AP_TRAMA_INTESTAZIONE || n > max - AP_TRAMA_INTESTAZIONE) {
        return 0;
    }

    /* Length is written one byte at a time, most significant first: big-endian
     * by definition, independent of how this machine stores integers. A memcpy
     * of uint32_t would be shorter and wrong on ARM64, with nothing flagging it
     * until testing against the emulator. */
    dest[0] = (unsigned char)((n >> 24) & 0xFFu);
    dest[1] = (unsigned char)((n >> 16) & 0xFFu);
    dest[2] = (unsigned char)((n >> 8) & 0xFFu);
    dest[3] = (unsigned char)(n & 0xFFu);

    if (n > 0) {
        memcpy(dest + AP_TRAMA_INTESTAZIONE, testo, n);
    }
    return AP_TRAMA_INTESTAZIONE + n;
}

int ap_trama_estrai(const unsigned char *buf, size_t n,
                    char *testo, size_t max_testo, size_t *lung, size_t *usati)
{
    uint32_t dichiarata;

    if (buf == NULL || n < AP_TRAMA_INTESTAZIONE) {
        return 0;
    }

    dichiarata = ((uint32_t)buf[0] << 24) | ((uint32_t)buf[1] << 16) |
                 ((uint32_t)buf[2] << 8) | (uint32_t)buf[3];

    /* THE CAP IS CHECKED BEFORE COUNTING PRESENT BYTES, and the order is the
     * whole point of this function. Checking "have enough arrived?" first
     * would answer 0 to a four-gigabyte length, and the caller would keep
     * accumulating forever waiting for bytes nobody will send. The listener is
     * on 127.0.0.1: that length may be corrupt, or chosen on purpose by
     * anything running on the machine. */
    if (dichiarata > (uint32_t)AP_TETTO_BYTE) {
        return -1;
    }

    /* Caller's buffer smaller than the announced text: a caller error rather
     * than a wire error, but the consequence is the same -- this frame cannot
     * be delivered, and skipping it would leave the stream misaligned forever.
     * Treated like the cap: -1, close. This does not happen in the shell,
     * because buffers are sized to AP_TETTO_BYTE. */
    if ((size_t)dichiarata > max_testo) {
        return -1;
    }

    /* Subtraction rather than addition, again to avoid overflowing n. */
    if (n - AP_TRAMA_INTESTAZIONE < (size_t)dichiarata) {
        return 0;
    }

    if (dichiarata > 0) {
        memcpy(testo, buf + AP_TRAMA_INTESTAZIONE, (size_t)dichiarata);
    }
    if (lung != NULL) {
        *lung = (size_t)dichiarata;
    }
    if (usati != NULL) {
        *usati = AP_TRAMA_INTESTAZIONE + (size_t)dichiarata;
    }
    return 1;
}

void ap_eco_ricorda(ApEco *e, const char *testo, size_t n)
{
    if (e == NULL || (testo == NULL && n > 0)) {
        return;
    }

    /* Above the cap, DO NOT truncate and DO NOT forget: leave everything as it
     * was.
     *
     * It cannot arrive from the wire -- ap_trama_estrai closes first -- but
     * copying more than a mebibyte into a one-mebibyte field is the bug you do
     * not want to discover in production. Of the three possible outcomes,
     * truncating would mistake a different text with the same prefix for an
     * echo, and clearing would forget the last good value, reopening the loop
     * right while refusing something. Doing nothing is the only choice that
     * does not worsen state: that text simply will not be recognized, and
     * ap_trama_componi will refuse to send it anyway. */
    if (n > (size_t)AP_TETTO_BYTE) {
        return;
    }

    if (n > 0) {
        memcpy(e->ultimo, testo, n);
    }
    e->lung = n;
}

bool ap_eco_uguale(const ApEco *e, const char *testo, size_t n)
{
    if (e == NULL || (testo == NULL && n > 0)) {
        return false;
    }

    /* Length first, and memcmp rather than strcmp: text that starts like the
     * remembered text and continues is not an echo, and dropping it would lose
     * a real copy the user made. Clipboard text can also contain a NUL, and a
     * string function would stop there. */
    if (e->lung != n) {
        return false;
    }
    if (n == 0) {
        return true;
    }
    return memcmp(e->ultimo, testo, n) == 0;
}
