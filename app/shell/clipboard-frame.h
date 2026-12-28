/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* clipboard-frame.h -- the shared clipboard wire frame and echo guard.
 *
 * WHY IT EXISTS AS A SEPARATE MODULE. The "copy and paste between Windows and
 * Android" feature is mostly made of things a unit test cannot touch: a
 * Winsock listener, WM_CLIPBOARDUPDATE, a running emulator. The three decisions
 * that can instead be SILENTLY WRONG -- the length byte order, the boundary
 * between two frames inside a TCP stream, and recognizing text that just
 * arrived from the other side -- all live in here, where they can be tested in
 * milliseconds without starting anything.
 *
 * NO windows.h, NO Winsock, NO shell headers: only <stdint.h>, <stdbool.h> and
 * <stddef.h>. That is not a promise left to a comment, it is verified on every
 * run: the line in app/scripts/test-shell.sh compiles test-clipboard-frame.c
 * together with clipboard-frame.c ALONE. The day this module starts calling
 * the log or a socket, that test stops compiling. It is the same property
 * winq-queue defends toward QEMU.
 *
 * THE FORMAT IS SHARED WITH THE GUEST APP, which reads it in Java with
 * DataInputStream.readInt() -- big-endian, i.e., network byte order. On ARM64
 * native order is little-endian: composing the length with a memcpy of the
 * integer would compile, slip past review, and produce a 16 MiB frame instead
 * of a one-line frame. That is why the four bytes are written and read by hand,
 * one byte at a time.
 */
#ifndef APPUNTI_TRAMA_H
#define APPUNTI_TRAMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The cap.
 *
 * REFUSE, DO NOT TRUNCATE. Half-truncated text is worse than text that never
 * arrived: whoever pastes does not see the cut and thinks they copied
 * everything. A refusal is noticed right away -- the other side's clipboard
 * stays what it was -- and leaves a line in the log.
 *
 * 1 MiB is a sizing choice, not a measurement: it is orders of magnitude above
 * any text a person really copies, and below the threshold where keeping one
 * copy per side becomes a problem. It lives in a single place so changing it
 * stays a one-line edit. */
#define AP_TETTO_BYTE (1024 * 1024)

/* The length bytes preceding the text. Named because the "4" is also needed
 * by callers sizing read buffers in tests, and a bare 4 scattered through the
 * code is a 4 that one day becomes 2 in only one place. */
#define AP_TRAMA_INTESTAZIONE 4

/* Composes: 4 big-endian length bytes + UTF-8 text, without terminator.
 * Returns bytes written, or 0 if it does not fit or if text exceeds
 * AP_TETTO_BYTE.
 *
 * Returning 0 writes NOTHING to dest: there is no half-written frame that a
 * caller could send by mistake by ignoring the return value.
 * n == 0 is valid and produces a frame of four zero bytes alone: whether
 * sending an empty clipboard makes sense is a product decision belonging to
 * the caller, not a format structure. */
size_t ap_trama_componi(const char *testo, size_t n, unsigned char *dest, size_t max);

/* Extracts one complete frame from a buffer that may hold a partial one.
 *  1 = one frame extracted, *usati = how many bytes to consume
 *  0 = more bytes needed
 * -1 = length over the cap: the caller MUST close the connection
 *
 * The cap is checked on the FOUR HEADER BYTES ALONE, before checking how many
 * bytes have actually arrived: it is the only way not to wait around for the
 * four gigabytes a corrupt length -- or hostile one, since the listener is on
 * 127.0.0.1 -- can declare.
 *
 * On 0 and -1 neither *lung nor *usati is touched, and testo stays as it was:
 * a caller that reads those values without checking the result finds what it
 * put there, not garbage that looks like a result.
 *
 * Extracted text is NOT NUL-terminated: the length is in *lung, and callers
 * work on the first n bytes. max_testo smaller than the declared length gives
 * -1 like the cap, because what cannot be delivered cannot be skipped without
 * losing stream alignment. */
int ap_trama_estrai(const unsigned char *buf, size_t n,
                    char *testo, size_t max_testo, size_t *lung, size_t *usati);

/* THE ECHO GUARD. Remembers the LAST value received from the other side: not
 * a flag, not a counter, the value. Without it, host and guest bounce the same
 * text back and forth forever.
 *
 * Why the value and not a flag: writing to the clipboard triggers the change
 * notification, but it is NOT the only way it fires, and when it fires is
 * unknown. An "I am writing" flag raised and lowered would be a bet on timing;
 * comparing against the value holds regardless of when the notification
 * arrives, and its only side effect is that manually re-copying the exact
 * same text does not re-send it -- invisible, because the other side already
 * has it.
 *
 * WARNING: ApEco weighs a full AP_TETTO_BYTE. Do not put it in a local
 * variable -- the default stack on Windows is 1 MiB and it blows before the
 * first line. Make it static or heap-allocated. */
typedef struct { char ultimo[AP_TETTO_BYTE]; size_t lung; } ApEco;
void ap_eco_ricorda(ApEco *e, const char *testo, size_t n);
bool ap_eco_uguale(const ApEco *e, const char *testo, size_t n);

#endif
