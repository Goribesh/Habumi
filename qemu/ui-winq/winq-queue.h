/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-queue.h -- the queue between the window thread and the main loop.
 *
 * WHY IT EXISTS. The message pump lived inside a QEMU main-loop timer, so a
 * Windows modal loop -- holding the border, dragging the window -- stopped the
 * main loop and with it the virtual machine: MEASURED on 04/08/2026, a
 * 23,848 ms stall while holding the border versus zero stalls at rest. The
 * window moved to its own thread, and this module is the boundary between the
 * two.
 *
 * THE RULE THIS MODULE ENFORCES: the wndproc calls NOTHING in QEMU. It
 * translates every message into a record and enqueues it; the main loop drains
 * and calls. A wndproc that took the BQL and then entered DefWindowProc would
 * recreate the bug silently.
 *
 * NO QEMU IN HERE, and it is verifiable rather than promised:
 * qemu/scripts/test-coda.sh compiles winq-queue.c STANDALONE, without the QEMU
 * tree and without any other winq source. If this module ever starts calling
 * QEMU, that test stops compiling.
 *
 * windows.h IS included, for CRITICAL_SECTION. The boundary that matters is
 * QEMU: keeping Win32 inside means the test exercises THE SAME code as the
 * product, instead of a variant compiled just to be tested -- which is a way
 * of testing something else.
 */
#ifndef WINQ_CODA_H
#define WINQ_CODA_H

#include <stdbool.h>
#include <stdint.h>

/* How many records fit.
 *
 * The digitizer produces at 120 Hz, i.e. one event every 8.3 ms: 256 records
 * are roughly TWO SECONDS of continuous input, while the consumer drains on
 * every wakeup and in any case on every 5 ms tick. This is a sizing choice,
 * not a measurement, kept in one place so changing it stays a one-line edit. */
#define WINQ_CODA_QUANTI 256

/* Record types. Cover everything the wndproc used to do itself. */
enum {
    WINQ_REC_PUNTATORE = 1,
    WINQ_REC_TASTO,
    WINQ_REC_ROTELLA,
    WINQ_REC_DIMENSIONE,
    WINQ_REC_ESPONI,
    WINQ_REC_CHIUSURA,
    WINQ_REC_HOST_SUSPEND,
    WINQ_REC_HOST_RESUME
};

/* Pointer event type.
 *
 * The three numbers are copied from QEMU's InputMultiTouchType instead of
 * including the enum, because including it would pull in QEMU and destroy the
 * property written at the top of this file. The risk -- that QEMU someday
 * renumbers them and nobody notices -- is closed in winq-loop.c by three
 * QEMU_BUILD_BUG_ON checks: if they diverge, the build stops. */
enum {
    WINQ_TOCCO_BEGIN  = 0,
    WINQ_TOCCO_UPDATE = 1,
    WINQ_TOCCO_END    = 2
};

/* A record.
 *
 * FLAT, NOT A UNION, on purpose: each is about fifty bytes, the queue holds
 * 256, and a union would require discriminant discipline that buys nothing
 * here. With a flat record, reading a field for the wrong type yields zero,
 * not garbage. */
typedef struct WinqRec {
    int32_t  tipo;        /* WINQ_REC_* */

    /* WINQ_REC_PUNTATORE */
    uint32_t id;          /* Windows pointer ID, or WINQ_MOUSE_ID */
    int32_t  x, y;        /* CLIENT area coordinates */
    int32_t  tocco;       /* WINQ_TOCCO_* */
    bool     pos_valida;  /* false: consumer reuses the last known position */

    /* WINQ_REC_TASTO */
    uint64_t vk;          /* wParam */
    int64_t  info;        /* lParam */
    bool     premuto;

    /* WINQ_REC_ROTELLA */
    int32_t  delta;

    /* WINQ_REC_DIMENSIONE */
    int32_t  w, h;

    /* WINQ_REC_CHIUSURA */
    bool     guscio_ha_risposto;
    bool     inatteso;    /* message loop exited on its own: fault */

    /* HOST_SUSPEND: duplicated event handle owned by the consumer. */
    uint64_t power_ack;
} WinqRec;

/* Must be called once before anything else: initializes the lock. */
void winq_coda_init(void);

/* Producer, i.e. the window thread. Returns false if the queue is FULL: the
 * wait policy is NOT here, it belongs in the caller, because waiting is a
 * product decision and this is a data structure. */
bool winq_coda_metti(const WinqRec *r);

/* Consumer, i.e. the main loop. Returns false when nothing is left, and in
 * that case leaves *r untouched. */
bool winq_coda_prendi(WinqRec *r);

/* How many records the producer dropped because the queue was full and its
 * wait timed out. Counted, not silenced: silent drops are how this code has
 * already hurt itself several times. */
void winq_coda_conta_scarto(void);
unsigned long winq_coda_scartati(void);

#endif
