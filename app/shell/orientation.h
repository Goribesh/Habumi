/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HABUMI_ORIENTATION_H
#define HABUMI_ORIENTATION_H

#include <stdbool.h>
#include "shell.h"

/* Pure parser for "mCurrentRotation=ROTATION_{0,90,180,270}" from
 * "dumpsys window displays". Returns true and writes 0..3 on match. */
bool orientamento_leggi_dumpsys(const char *testo, unsigned *rotazione);

/* Callback invoked on the UI thread when presentation dimensions change. */
void orientamento_schermo_callback(void (*callback)(int, int));

/* Records the physical guest panel size and active rotation applied by
 * COMANDO_SINCRONIZZA_ROTAZIONE or manual COMANDO_RUOTA so the watcher never
 * sends duplicate pipe updates or races with manual rotation. */
void orientamento_notifica(int phys_w, int phys_h, unsigned rotazione);

/* Advances the asynchronous app-orientation watcher on the UI thread. */
void orientamento_tick(const Config *c, bool vm_pronto, bool chiudendo);

/* Cancels any in-flight ADB probe and clears session state. */
bool orientamento_reset(void);

#endif
