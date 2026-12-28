/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* hyperv.c -- is the Windows hypervisor present?
 *
 * THE PROBLEM IT SOLVES. QEMU runs with -accel whpx. If the "Windows Hypervisor
 * Platform" feature is not enabled on the machine, QEMU exits IMMEDIATELY,
 * three times in a row, and startup fails. Anyone who just unpacked the package
 * sees a QEMU error and has to GUESS that the fix is a Windows feature: no line
 * names it.
 *
 * WHY WE DO NOT ASK QEMU. Launching it with an empty machine and reading the
 * error would test exactly what will happen next, which is a real virtue.
 * However, it costs a process on every launch, and above all it INFERS FROM A
 * STRING what is asked here of a documented function: QEMU's error text
 * changes across versions, the capability code does not.
 *
 * WHY NOT Get-WindowsOptionalFeature: measured, it requires elevated
 * privileges. A product that promises not to ask for administrator cannot use
 * it even just to check.
 *
 * WHY THE DLL IS LOADED AT RUNTIME INSTEAD OF LINKED. On a machine where the
 * feature is not installed WinHvPlatform.dll MAY NOT EXIST, and a static link
 * would prevent the program from starting at all -- right in the case this file
 * exists to explain. Runtime loading turns that absence into an answer instead
 * of a crash.
 *
 * MEASURED on this machine with a throwaway probe:
 *     LoadLibraryA(WinHvPlatform.dll) = 00007FFADF9C0000
 *     GetProcAddress(WHvGetCapability) = 00007FFADF9E6D80
 *     hr = 0x00000000  scritti = 4  presente = 1
 * Also verified that WinHvEmulation.dll is NOT present while WinHvPlatform.dll
 * is: looking for the second would give a false negative on a working PC. */
#include <stdio.h>
#include <stdlib.h>   /* getenv, for the test hook */
#include <string.h>   /* strcmp, likewise */
#include <windows.h>
#include "shell.h"

/* WinHvPlatform.h types are not included: that header may be missing from the
 * toolchain, and only ONE field of ONE struct is needed here.
 * WHvCapabilityCodeHypervisorPresent is 0. */
#define HV_CAP_PRESENTE 0x00000000u

typedef HRESULT (WINAPI *HvGetCap)(UINT32, void *, UINT32, UINT32 *);

/* The whole rule, on one line, separated from detection on purpose: it is the
 * only part testable without a hypervisor-less machine, and it is where a bug
 * would do damage. See test-hyperv.c. */
bool hyperv_deve_fermare(HypervEsito e)
{
    return e == HYPERV_NO;
}

HypervEsito hyperv_presente(void)
{
    HMODULE dll;
    HvGetCap get_cap;
    UINT32 presente = 0;
    UINT32 scritti = 0;
    HRESULT hr;

    /* A TEST HOOK, intentionally left in the product.
     *
     * The "hypervisor missing" path cannot be exercised on this machine: it is
     * present here. Without this variable the only way to test the message
     * would be disabling the Windows feature and rebooting, making the dev
     * machine unusable just to verify text.
     *
     * It is NOT a backdoor: it responds only to two exact values, does nothing
     * beyond returning a status, touches no files, and anyone reading the code
     * also reads why it exists. The worst case if someone sets it is that the
     * emulator refuses to start and says why.
     *
     * It stays in the product instead of behind #ifdef because it is needed on
     * the shipped binary itself: that is where we want to verify what the user
     * sees, not on a different build. */
    {
        const char *finto = getenv("GUSCIO_HYPERV_FINTO");

        if (finto && !strcmp(finto, "no")) {
            return HYPERV_NO;
        }
        if (finto && !strcmp(finto, "nonso")) {
            return HYPERV_NON_SO;
        }
    }

    /* The missing DLL IS the answer: the feature is not installed. */
    dll = LoadLibraryA("WinHvPlatform.dll");
    if (!dll) {
        return HYPERV_NO;
    }

    get_cap = (HvGetCap)(void *)GetProcAddress(dll, "WHvGetCapability");
    if (!get_cap) {
        /* The DLL exists but lacks the function: a situation we cannot
         * interpret, not a negative answer. Do not block anyone over this. */
        FreeLibrary(dll);
        return HYPERV_NON_SO;
    }

    hr = get_cap(HV_CAP_PRESENTE, &presente, (UINT32)sizeof(presente), &scritti);
    FreeLibrary(dll);

    /* Also check how many bytes were written: a call that succeeds while
     * filling less than expected would leave "presente" at its initial 0,
     * which would be read as "hypervisor missing" -- a false negative that
     * blocks a healthy machine. */
    if (FAILED(hr) || scritti != sizeof(presente)) {
        return HYPERV_NON_SO;
    }
    return presente ? HYPERV_SI : HYPERV_NO;
}
