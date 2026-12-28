/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-keymap.h -- the key map, and NOTHING ELSE.
 *
 * This module does not include Windows, does not include QEMU, and does not
 * touch the screen: it takes a path and returns actions in per mille. It has
 * the same property as winq-queue.c and winq-coord.c, so it can be tested
 * without a VM. qemu/scripts/test-mappa.sh is the executable documentation of
 * this boundary: if this file ever starts calling Windows, that compile line
 * stops working. */
#ifndef WINQ_MAPPA_H
#define WINQ_MAPPA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAPPA_TOCCHI_MAX   32

/* The worst case is NOT the joystick's BEGIN+UPDATE (two actions): it is
 * mappa_rilascia_tutto with every finger down, i.e. 32 touches plus the
 * joystick. Sizing for two here would truncate releases in the very case
 * meant to prevent stuck fingers. */
#define MAPPA_AZIONI_MAX   (MAPPA_TOCCHI_MAX + 1)

/* Synthetic finger IDs, intentionally high: the IDs Windows puts in pointer
 * messages are small integers, so they never collide inside
 * winq_slot_per_pointer, which compares by ID. */
#define MAPPA_ID_JOYSTICK  0x4D000000u
#define MAPPA_ID_TOCCO(i) (0x4D000001u + (uint32_t)(i))

typedef enum {
    MAPPA_AZ_BEGIN,
    MAPPA_AZ_UPDATE,
    MAPPA_AZ_END
} MappaTipoAzione;

typedef struct {
    MappaTipoAzione tipo;
    uint32_t        id;
    int32_t         x_pm, y_pm;   /* per mille; ignored when tipo is END */
} MappaAzione;

typedef struct Mappa Mappa;

Mappa *mappa_crea(void);
void   mappa_distruggi(Mappa *m);

/* Client-area dimensions, in pixels. NUMBERS ONLY: the module does not look
 * at any window; the caller passes them in.
 *
 * Needed because the joystick radius is in per mille of the SHORT SIDE (spec
 * section 4), whereas coordinates are in per mille of width and height.
 * Without these two measurements the module cannot convert between the two
 * units and the same radius would move the finger a different distance in
 * PIXELS on each axis: on 1600x900 with radius 120, "right" would move 192 px
 * and "up" 108 -- an elliptical stick, the exact bug diagonal normalization
 * is meant to avoid, recreated in pixels. The same applies in learn mode,
 * where without these measurements the same visual gesture would yield nearly
 * double the radius depending on direction.
 *
 * Call when the map is loaded and on EVERY client-area change. Until set (or
 * if either is <= 0, e.g. while minimized) the module behaves as on a SQUARE
 * area, i.e. as before this function existed: the only sensible answer when
 * nothing can be deduced, and it avoids dividing by zero.
 *
 * Not part of the FILE: mappa_carica preserves them across loads, or switching
 * profiles would silently restore the elliptical stick until the next resize. */
void mappa_imposta_proporzioni(Mappa *m, int larghezza_px, int altezza_px);

/* Conversion between pixels along a client-area side and per mille, both ways.
 *
 * Kept HERE, rather than in the caller that owns the window, for two reasons:
 * they are just numbers, and the spec (section 13) requires
 * pixel->permille->pixel to return within one pixel -- a property that can
 * only be tested where we can compile without a VM.
 *
 * BOTH round to nearest instead of truncating: with two consecutive
 * truncations on a 2880 px side, 2879 became 999 per mille and returned 2877,
 * two pixels off, so learn mode wrote a different point than the one clicked.
 *
 * mappa_pm_a_px CLAMPS to lato_px-1: 1000 per mille is a legal value in the
 * format, but pm * lato / 1000 with pm = 1000 would yield lato, one pixel
 * OUTSIDE the client area, and the touch would be rejected downstream --
 * "touch SPACE 500 1000" never fired, silently.
 *
 * With lato_px <= 0 (minimized window) they return zero: there is no pixel to
 * point to, and dividing by zero would be worse. */
int mappa_pm_a_px(int pm, int lato_px);
int mappa_px_a_pm(int px, int lato_px);

/* Reads the file. REJECTS EVERYTHING if any line is malformed: no half maps.
 *
 * On error returns false, writes the reason into errore (NUL-terminated) and
 * the line number into riga. ON ERROR THE MAP STAYS EMPTY rather than
 * reverting to the previous one: an old map surviving a failed load is how you
 * think you switched profiles while still playing with the old one. Dimensions
 * set with mappa_imposta_proporzioni are NOT lost: they are a window property,
 * not a file property.
 *
 * The joystick is validated AS A WHOLE rather than field by field: cx-r, cx+r,
 * cy-r, and cy+r must all stay in 0..1000. "joystick WASD 200 750 250" has all
 * three fields in range but puts the finger at -50 per mille when A is pressed:
 * the record is dropped downstream and only "left" stops working, with nothing
 * saying why.
 *
 * The check is PER AXIS and uses the already-set aspect dimensions with the
 * same conversions used at runtime: the radius is in per mille of the short
 * side, cx and cy in per mille of their own axes. Comparing them directly
 * rejects valid profiles -- on 1600x900 "joystick WASD 150 500 200" puts the
 * finger at 37 per mille, well inside, yet was rejected with an untrue
 * message. Without dimensions, the square case applies.
 *
 * All four joystick keys must be DISTINCT: "joystick WWWW" would be accepted
 * with three of its four slots dead. */
bool mappa_carica(Mappa *m, const char *percorso,
                  char *errore, size_t errore_n, int *riga);

/* Translates a key press or release.
 *
 * vk           Windows virtual-key code
 * ripetizione  true if auto-repeat (LPARAM bit 30). Windows sends WM_KEYDOWN
 *              repeatedly while a key is held; without dropping repeats a held
 *              touch would become a burst of BEGINs.
 *
 * Returns how many actions were written to az. ZERO means "this key is not
 * mapped": the caller delivers it to the guest as a key, as before. */
int mappa_tasto(Mappa *m, int vk, bool premuto, bool ripetizione,
                MappaAzione *az, int az_max);

/* True if this key belongs to the map even when mappa_tasto produced no
 * actions. Used by the caller NOT to forward it to the guest: without it,
 * holding W would emit actions once and then the letter "w" on every repeat.
 *
 * CONSULT ONLY ON A PRESS, never on a release, because of stuck keys in the
 * guest: if the map turns ON while W is already held (end of learn mode,
 * picking a profile from the menu), the guest already received KEY_W DOWN as a
 * normal key. On release mappa_tasto returns zero -- nothing changed for the
 * map, that key was not down -- and a caller treating "it's mine" as suppress
 * would drop the KEYUP: the guest would keep W held forever, with Android
 * auto-repeat on top and no way out. Suppression only exists to drop
 * auto-repeat, which is always a PRESS. An UP delivered without its DOWN, in
 * the legitimate case, is harmless. */
bool mappa_tasto_e_mio(const Mappa *m, int vk);

/* Releases every synthetic finger still down. Returns how many ENDs were
 * written. Call when the map is turned off, when the window loses focus, and
 * before switching profiles: without it, the guest is left with a stuck
 * finger. */
int mappa_rilascia_tutto(Mappa *m, MappaAzione *az, int az_max);

/* --- learn mode ---
 *
 * The caller converts the click to per mille and passes it here. Saving to
 * file is a separate function so the module remains testable without touching
 * disk: tests call the first functions and inspect results via mappa_tasto. */
typedef enum {
    MAPPA_IMPARA_TOCCO,
    MAPPA_IMPARA_JOYSTICK
} MappaImparaTipo;

/* Returns false, WITHOUT entering learn mode, when tipo is
 * MAPPA_IMPARA_JOYSTICK and any of W, A, S, D is already a touch. The four
 * joystick keys are ALWAYS W, A, S, D: the conflict is already known here,
 * before any click, so there is no need to wait for mappa_impara_punto to
 * discover it. Without this check learn mode could bind the joystick over a
 * key already assigned to a touch, mappa_salva would write that file, and
 * mappa_carica would reject it right after: the same module producing a file
 * it cannot reload. For MAPPA_IMPARA_TOCCO it always returns true: the key is
 * not known yet, and the check stays in mappa_impara_tasto. */
bool mappa_impara_inizia(Mappa *m, MappaImparaTipo tipo);

/* Returns true if there was actually an active learn mode to cancel. */
bool mappa_impara_annulla(Mappa *m);

/* Key to assign. Ignored for the joystick, which always uses WASD.
 * Returns false if the key is not among the recognized ones. */
bool mappa_impara_tasto(Mappa *m, int vk);

/* Outcome of a learn-mode click. THREE states instead of a bool, because with
 * two, "incomplete" and "impossible" get conflated: when touches were already
 * at MAPPA_TOCCHI_MAX the module closed learn mode and returned false, the
 * caller read false as "needs another click" and kept its own flag set. From
 * then on the two states diverged -- every click went into a void, the map
 * stayed off, no log line -- and the only way out was a shortcut the user has
 * no reason to try. */
typedef enum {
    MAPPA_ESITO_ANCORA,    /* something still missing: learn mode stays OPEN */
    MAPPA_ESITO_FATTO,     /* assignment complete, learn mode CLOSED */
    MAPPA_ESITO_FALLITO    /* impossible: learn mode CLOSED, nothing written */
} MappaImparaEsito;

/* A learn-mode click, in per mille.
 *
 * MAPPA_ESITO_FATTO when the assignment is complete and learn mode closed: on
 * the first click for a touch, on the second for the joystick -- center, then
 * a point on the edge setting the radius.
 *
 * MAPPA_ESITO_ANCORA when learn mode stays open: the first joystick click, or
 * a touch click arriving BEFORE the key to assign (mappa_impara_tasto has not
 * yet been called successfully). The caller knows which one it is -- it knows
 * the type -- and must log it: a click that does nothing and prints nothing
 * looks like a bug.
 *
 * MAPPA_ESITO_FALLITO when the assignment cannot be made and learn mode closed
 * on its own: no open learn mode; or already MAPPA_TOCCHI_MAX touches (touch
 * only); or, for the joystick, a radius that would become ZERO -- center
 * exactly on an edge, or two clicks on the same point. The caller must also
 * close its OWN state and log it.
 *
 * An already-assigned key is REPLACED rather than added a second time: two
 * lines for the same key are a parse error, and learn mode must not be able
 * to write an unreadable file. For the same reason the joystick radius is
 * CLAMPED just enough to keep the circle inside 0..1000 on both axes:
 * mappa_carica rejects a joystick extending outside the area, and this mode
 * must not produce one.
 *
 * Clamping to ZERO is not written: a zero-radius stick has BEGIN and UPDATE at
 * the same point, reloads without error, and produces no direction. A failure
 * the caller announces is better than a map that loads and does nothing. */
MappaImparaEsito mappa_impara_punto(Mappa *m, int x_pm, int y_pm);

/* Radius from the LAST completed joystick learn mode: what the gesture
 * MEASURED and what ended up in the map. Returns false if none has completed
 * in this map (including after mappa_carica, which clears everything, and
 * after mappa_impara_inizia, which starts over).
 *
 * EXISTS BECAUSE CLAMPING IS OTHERWISE INVISIBLE. The caller compares the two
 * numbers and, if they differ, logs it alongside "saved": without it, the
 * common case -- a game's stick sitting in a CORNER, where the allowed max is
 * small -- yields a stick that works but "pulls" a different distance than
 * measured, with nothing explaining why. On two clicks that would yield radius
 * zero, mappa_impara_punto returns MAPPA_ESITO_FALLITO, and these two numbers
 * tell the caller why: usato is zero. */
bool mappa_impara_raggio(const Mappa *m, int *misurato, int *usato);

/* Rewrites the file from the in-memory map, PRESERVING the leading comment
 * block in the existing file (lines starting with '#' before the first data
 * line) and re-emitting it at the top of the new file. Without it, the first
 * "learn a key" silently wiped the six format-documentation lines in
 * runtime/keymaps/default.txt and any user notes.
 *
 * If the file does not exist or has no leading comments, the fixed header is
 * written. Comments in the MIDDLE and at the END are not preserved, nor is a
 * comment line longer than the reader accepts, which ends the header instead
 * of entering it truncated: limits stated in the spec, section 14.
 *
 * Also returns false when WRITING fails, not just opening: the file is
 * truncated immediately, so a full disk leaves a truncated map whose user
 * comments cannot be reconstructed from memory. A "saved" log line over a half
 * file is how data loss goes unnoticed until the next boot. */
bool mappa_salva(Mappa *m, const char *percorso, char *errore, size_t errore_n);

#endif /* WINQ_MAPPA_H */
