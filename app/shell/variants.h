/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* variants.h -- which Android image boots, and what is missing to boot it.
 *
 * PURE MODULE: no Win32, no networking, no other shell modules.
 * In test-shell.sh the dependency line is empty, and that is this boundary made
 * executable: the day this file opens a connection or calls the log, its test
 * stops compiling. */
#ifndef VARIANTI_H
#define VARIANTI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VAR_SHA256_CIFRE  64          /* 32 bytes in hex */
#define VAR_NOME_MAX     128
#define VAR_PERCORSO_MAX 260          /* MAX_PATH, without including windows.h */
/* Generous headroom: the longest URL seen so far (the authentic excerpt in
 * prova_manifesto_spaziatura_vera, test-variants.c) uses about 160. Same size
 * as the buffers main.c used for the reconstructed URL before this field
 * existed. */
#define VAR_URL_MAX      512

typedef enum { VAR_VANILLA = 0, VAR_GAPPS = 1, VAR_QUANTE = 2 } VarNome;

/* Single key shared by config reader and writer. */
#define VAR_CONFIG_CHIAVE "variant"

/* Replaces the selection, migrates "variante", and drops duplicate keys.
 * Preserves all other lines; adds a newline before the key if the file lacked
 * one. Returns bytes written (without NUL), or zero if there is no room: in
 * that case the caller must not save the buffer. */
size_t var_config_riscrivi(const char *testo, VarNome v,
                          char *fuori, size_t max);

/* What is known about an image: downloaded filename, its hash, and how many
 * bytes it must have. Empty (nome[0] == 0) if it has never been selected.
 *
 * datetime AND url ARE TRANSIENT ONLY: var_manifesto_piu_recente fills them
 * from the chosen entry's "datetime" and "url" fields -- datetime for the
 * vendor build check (var_vendor_build_avviso below), url because it is the
 * REAL address to download from, instead of one reconstructed from a base plus
 * filename. Reconstruction is a trap: SourceForge paths are NOT identical
 * across image types (system has the "lineage/" segment, vendor does not), and
 * the next type added falls into it silently -- the manifest already has its
 * url. var_stato_leggi and var_stato_scrivi touch neither -- the state file
 * stays four fields, as always -- so after a write-and-read round-trip they
 * are 0 and empty string, not the values from when the entry was chosen. */
typedef struct {
    char     file[VAR_NOME_MAX];
    char     sha256[VAR_SHA256_CIFRE + 1];
    uint64_t byte;
    uint64_t datetime;
    char     url[VAR_URL_MAX];
} VarVoce;

typedef struct {
    VarVoce voci[VAR_QUANTE];
    VarVoce vendor;        /* unique, shared by both variants, has no /data */
} VarStato;

/* Variant name as written in config.txt and in the state file.
 * Returns "vanilla" or "gapps". */
const char *var_testo(VarNome v);

/* The inverse: returns false if the text is not a known variant. The caller
 * decides what to do -- the spec says: fall back to vanilla and log it. */
bool var_da_testo(const char *s, VarNome *fuori);

/* The two paths used to boot this variant, relative to the project root.
 * They are fixed and do not depend on state: this is the spec table. */
void var_percorsi(VarNome v, const char **immagine, const char **dati);

/* Reads runtime/variants.txt. A missing file is NOT an error: it is the state
 * of someone who has not chosen anything yet, yielding an empty VarStato.
 * On a malformed line returns false and fills errore and riga. */
bool var_stato_leggi(VarStato *s, const char *percorso,
                     char *errore, size_t errore_n, int *riga);

/* Rewrites runtime/variants.txt completely. Opens with "wb": on Windows "w"
 * would translate every \n to \r\n. */
bool var_stato_scrivi(const VarStato *s, const char *percorso,
                      char *errore, size_t errore_n);

/* What is missing before a variant can boot. The four states the menu must be
 * able to display. */
typedef enum {
    VAR_PRONTA,            /* image present with expected hash, data present */
    VAR_MANCA_IMMAGINE,    /* never downloaded, or the file is gone */
    VAR_MANCA_DATI,        /* image fine, /data must be created */
    VAR_IMPRONTA_SBAGLIATA /* file exists but is not the expected one: DO NOT boot */
} VarMancante;

/* immagine_c_e / dati_ci_sono / sha_del_file are checked by the caller, the
 * only one that can inspect disk: so this decision stays pure and testable.
 * sha_del_file may be NULL when the image is missing. */
VarMancante var_cosa_manca(const VarStato *s, VarNome v,
                           bool immagine_c_e, bool dati_ci_sono,
                           const char *sha_del_file);

/* Free bytes needed to bring a variant to PRONTA starting from the given state.
 * At PEAK: the archive coexists with the extracted image until deleted.
 * dati_byte is the size of the /data to create. */
uint64_t var_spazio_necessario(VarMancante m, uint64_t archivio_byte,
                               uint64_t estratto_byte, uint64_t dati_byte);

/* Picks the MOST RECENT entry from the manifest (highest datetime) and
 * extracts filename, sha256, bytes, datetime, and url.
 *
 * The manifest is Waydroid's official JSON at a fixed URL, with this shape
 * (including the space after the colon -- that is what the server actually
 * sends, not the compact no-space JSON one might imagine):
 *     {"response": [{"datetime": 1775188491,
 *                    "filename": "lineage-...-GAPPS-...-system.zip",
 *                    "id": "7706b04e...",
 *                    "romtype": "GAPPS", "size": 1171824911,
 *                    "url": "https://...", "version": "20.0"}, ...]}
 * Whitespace (space, tab, newline) between a field's colon and its value is
 * tolerated in both compact and spaced forms: see manifesto_salta_spazi in
 * variants.c.
 *
 * The "id" field IS the sha256: verified by comparing the 20260403 VANILLA
 * entry with the already-downloaded, verified file -- c3cf6ab5...127b and
 * 728517282 both match.
 *
 * The "url" field IS THE ADDRESS TO DOWNLOAD FROM, already complete: read as
 * is (see VarVoce.url for why it is no longer reconstructed from a fixed
 * base). Same length rule as filename: a url that does not fit in VAR_URL_MAX
 * bytes fails the entry rather than truncating -- a truncated address would
 * download an HTML error page and call it an image.
 *
 * This is NOT a general JSON parser, on purpose: it looks for the needed
 * fields and rejects everything else. A general parser would be more code to
 * test for reading a file whose shape we do not control.
 *
 * json is NOT NUL-terminated: it arrives from the network, and n is its real
 * length. No entry or field is ever read past json + n. On false, *fuori is
 * untouched and errore explains why (no entries, missing field, wrong length,
 * truncated entry, ...). */
bool var_manifesto_piu_recente(const char *json, size_t n, VarVoce *fuori,
                               char *errore, size_t errore_n);

/* The vendor build the audio HAL in the initramfs was built for.
 *
 * This is the image's ro.vendor.build.date.utc field, which Waydroid's
 * manifest reports as "datetime": the same number, verified on our virgin
 * vendor.img and on the MAINLINE 20260403 entry (see verified facts in
 * .superpowers/sdd/rl-vincoli.md).
 *
 * Needed because the HAL is TIED to that build: overlaying it onto another
 * silently breaks audio, a fault no test can see. With this number the product
 * SAYS so instead of proceeding blindly. */
#define VENDOR_BUILD_ATTESA ((uint64_t)1775198504ULL)

/* Compares datetime -- the "datetime" field of the manifest entry chosen for
 * vendor, which var_manifesto_piu_recente puts in VarVoce.datetime -- against
 * VENDOR_BUILD_ATTESA.
 *
 * If they match, returns false and does not touch avviso: it is the build the
 * initramfs audio HAL was built for, no warning needed.
 *
 * If they differ, returns true and writes into avviso (at least 160 bytes) the
 * message to log, comparing the two timestamps: the caller PROCEEDS anyway --
 * a new vendor is always better than no vendor -- so whoever reads the log
 * knows what to check if audio sounds wrong. */
bool var_vendor_build_avviso(uint64_t datetime, char *avviso, size_t avviso_n);

#endif /* VARIANTI_H */
