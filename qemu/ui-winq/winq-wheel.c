/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-wheel.c -- see winq-wheel.h for why this file exists. */
#include "winq-wheel.h"

/* Windows WHEEL_DELTA. Redeclared here instead of including windows.h
 * because including it would make this file uncompilable standalone, i.e.
 * untestable without a VM -- which is the only reason this file exists.
 * The value has been fixed in the Windows API since 1995 and does not change. */
#define WINQ_ROTELLA_DELTA 120

int winq_rotella_scatti(int delta, int *resto)
{
    int totale;
    int scatti;

    if (!resto) {
        return 0;
    }
    totale = *resto + delta;
    /* Integer division in C truncates TOWARD ZERO, and here that is intended:
     * -300 gives -2 detents and remainder -60, symmetric with the positive case.
     * Rounding down (-3) would emit a detent the user did not make. */
    scatti = totale / WINQ_ROTELLA_DELTA;
    *resto = totale - scatti * WINQ_ROTELLA_DELTA;
    return scatti;
}
