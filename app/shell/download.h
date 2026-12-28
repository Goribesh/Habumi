/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* download.h -- networking and hashes. INTENTIONALLY THIN: only what has to
 * touch Windows lives here, while every decision lives in variants.c, which is
 * tested without a network.
 *
 * WinHTTP and BCrypt are built into Windows: no new dependency, HTTPS and
 * certificate verification included. */
#ifndef SCARICA_H
#define SCARICA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Called while the file is downloading. Returning false CANCELS the download. */
typedef bool (*ScaricaAvanzamento)(uint64_t fatti, uint64_t totali, void *dato);

bool scarica_testo(const char *url, char *fuori, size_t fuori_n,
                   char *errore, size_t errore_n);

/* Downloads to "<destinazione>.parziale" and RENAMES only after the sha256
 * matches: a half-written file must never be able to pass as a good image.
 * If the partial file already exists, resumes with Range instead of restarting. */
bool scarica_file(const char *url, const char *destinazione,
                  const char *sha256_atteso, uint64_t byte_attesi,
                  ScaricaAvanzamento avanti, void *dato,
                  char *errore, size_t errore_n);

bool scarica_sha256_file(const char *percorso, char *fuori65,
                         char *errore, size_t errore_n);

bool scarica_spazio_libero(const char *cartella, uint64_t *byte);
#endif
