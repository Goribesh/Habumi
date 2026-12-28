/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-wheel.h -- from Windows delta to wheel detents.
 *
 * WHY A SEPARATE FILE rather than a function inside winq-input.c: that file
 * includes windows.h and half of QEMU, so it cannot be compiled standalone, so
 * its logic cannot be tested without booting a VM -- and a VM costs two minutes
 * per attempt. This file includes nothing, so it can be tested in a second. It
 * is the same reason winq-coord.c exists.
 */
#ifndef WINQ_ROTELLA_H
#define WINQ_ROTELLA_H

/* Converts the WM_MOUSEWHEEL delta into signed whole detents, keeping in
 * *resto whatever is not enough to make one.
 *
 * WHY A REMAINDER IS NEEDED: precision touchpads send deltas SMALLER than 120
 * (WHEEL_DELTA), often 8 or 12 per finger movement. Discarding them would make
 * the wheel look broken on the Surface trackpad itself, i.e. on the
 * development machine.
 *
 * CONTRACT: resto must not be NULL, and must be the same across successive
 * calls (one mouse, one accumulator). If it is NULL, returns 0 without
 * writing anything. */
int winq_rotella_scatti(int delta, int *resto);

#endif /* WINQ_ROTELLA_H */
