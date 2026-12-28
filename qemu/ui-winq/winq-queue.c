/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-queue.c -- the ring buffer between the window thread and the main loop.
 *
 * See winq-queue.h for why this module exists and the rule it enforces. This
 * file only has the how.
 *
 * A LOCK, NOT A LOCK-FREE RING. With a single producer and a single consumer
 * you could avoid one using two atomic indices and an acquire/release pair. We
 * do not, and not out of laziness: a lock-free ring is only correct if the
 * barriers are right, and a wrong barrier gives no symptom on this machine and
 * an irreproducible one on the next -- the exact class of bug that costs the
 * most in this project. The critical section here copies about fifty bytes,
 * taken once per input event: its cost is below the noise floor of the path
 * that event traverses through virtio anyway.
 *
 * CRITICAL_SECTION instead of QemuMutex because this file does not include
 * QEMU: that is the property test-coda.sh makes executable. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "winq-queue.h"

static CRITICAL_SECTION coda_lucchetto;
static bool coda_pronta;

/* The ring.
 *
 * "quanti" instead of two free indices: with only head and tail, FULL and EMPTY
 * are the same state, and distinguishing them costs either a wasted slot or a
 * counter. A counter reads without thinking, and here the difference between
 * full and empty is the difference between dropping an event and not dropping
 * it. */
static WinqRec coda_anello[WINQ_CODA_QUANTI];
static int coda_testa;      /* next item to deliver */
static int coda_quanti;     /* how many are currently queued */
static unsigned long coda_scartati;

void winq_coda_init(void)
{
    InitializeCriticalSection(&coda_lucchetto);
    coda_testa = 0;
    coda_quanti = 0;
    coda_scartati = 0;
    coda_pronta = true;
}

bool winq_coda_metti(const WinqRec *r)
{
    bool esito;

    /* Before winq_coda_init the lock does not exist, and acquiring it would
     * touch uninitialized memory. Refuse instead of risking it: an event lost
     * before the window exists is not an event. */
    if (!coda_pronta) {
        return false;
    }
    EnterCriticalSection(&coda_lucchetto);
    if (coda_quanti >= WINQ_CODA_QUANTI) {
        esito = false;
    } else {
        int posto = (coda_testa + coda_quanti) % WINQ_CODA_QUANTI;

        coda_anello[posto] = *r;
        coda_quanti++;
        esito = true;
    }
    LeaveCriticalSection(&coda_lucchetto);
    return esito;
}

bool winq_coda_prendi(WinqRec *r)
{
    bool esito;

    if (!coda_pronta) {
        return false;
    }
    EnterCriticalSection(&coda_lucchetto);
    if (!coda_quanti) {
        /* Leave *r untouched: the caller may already have something in it, and
         * clearing it here would be an undocumented side effect. */
        esito = false;
    } else {
        *r = coda_anello[coda_testa];
        coda_testa = (coda_testa + 1) % WINQ_CODA_QUANTI;
        coda_quanti--;
        esito = true;
    }
    LeaveCriticalSection(&coda_lucchetto);
    return esito;
}

void winq_coda_conta_scarto(void)
{
    if (!coda_pronta) {
        return;
    }
    EnterCriticalSection(&coda_lucchetto);
    coda_scartati++;
    LeaveCriticalSection(&coda_lucchetto);
}

unsigned long winq_coda_scartati(void)
{
    unsigned long n;

    if (!coda_pronta) {
        return 0;
    }
    EnterCriticalSection(&coda_lucchetto);
    n = coda_scartati;
    LeaveCriticalSection(&coda_lucchetto);
    return n;
}
