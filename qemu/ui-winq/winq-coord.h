/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-coord.h
 * Pure window -> guest mapping for the -display winq backend.
 *
 * Deliberately free of QEMU or Windows dependencies: this is the only piece
 * of this work testable in isolation, without a VM and without a GPU, and it
 * must stay that way. */
#ifndef WINQ_COORD_H
#define WINQ_COORD_H
#include <stdbool.h>

typedef struct {
    int win_w, win_h;      /* usable window dimensions, in pixels */
    int guest_w, guest_h;  /* natural raw scanout dimensions */
    unsigned rotation;     /* clockwise rotations from 0 to 3 */
} WinqGeom;

/* Normalized coordinates: from the rotated display to the natural scanout. */
void winq_rotation_source_uv(unsigned rotation, double u, double v,
                            double *su, double *sv);

/* Rectangle occupied by the guest image inside the window, in pixels:
 * origin (*x, *y) and dimensions (*w, *h), with the black bars left outside.
 * Returns false if the geometry is not usable yet (minimized window or
 * unsized guest), and in that case leaves outputs untouched.
 *
 * Exists for a specific reason: drawing (winq-present.c) and touch
 * (winq_win_to_guest, below) must use THE SAME rectangle, otherwise the
 * image and the touched point diverge by a few pixels and the symptom -- a
 * touch landing next to where you pressed -- gets blamed on Android instead of
 * on two formulas written twice. One formula, two callers. */
bool winq_guest_rect(const WinqGeom *g, double *x, double *y,
                     double *w, double *h);

/* Converts a window point into guest space.
 * Returns true if the point is inside the image, false if it falls in the bars.
 * On false, *gx and *gy are left untouched. */
bool winq_win_to_guest(const WinqGeom *g, int wx, int wy, int *gx, int *gy);

#endif
