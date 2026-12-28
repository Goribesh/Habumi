/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-hyperv.c -- the DECISION, not detection.
 *
 * hyperv_presente() is not tested here, by choice: on this machine the
 * hypervisor is present, so it would always return HYPERV_SI and the test
 * could never fail. A test that cannot fail proves nothing.
 *
 * What is tested is hyperv_deve_fermare, which is where a bug would actually
 * cause harm: it is the function that decides whether a computer starts or not. */
#include <stdio.h>
#include "shell.h"

static int falliti;

#define CHECK(c) do { \
    if (!(c)) { printf("FALLITA riga %d: %s\n", __LINE__, #c); falliti++; } \
} while (0)

int main(void)
{
    int totali = 0;

    /* Only NO stops startup. */
    CHECK(hyperv_deve_fermare(HYPERV_NO) == true);   totali++;
    CHECK(hyperv_deve_fermare(HYPERV_SI) == false);  totali++;

    /* THE CASE THAT MATTERS: "could not ask" is NOT "not present".
     * If this line became true, an unfamiliar Windows version or an antivirus
     * blocking LoadLibrary would prevent startup on a machine that works
     * fine -- and the message would tell the user to enable a feature they
     * already enabled. */
    CHECK(hyperv_deve_fermare(HYPERV_NON_SO) == false); totali++;

    printf("test-hyperv: %d su %d passati\n", totali - falliti, totali);
    return falliti ? 1 : 0;
}
