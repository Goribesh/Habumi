/* SPDX-License-Identifier: GPL-2.0-only */
/* Asynchronous watcher for app-requested Android orientation changes (H03).
 *
 * All state belongs to the shell's UI thread. Runs only when the VM is ready,
 * not closing, no manual UI command is active, and initial guest geometry has
 * been synced by COMANDO_SINCRONIZZA_ROTAZIONE. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "orientation.h"

#define ORIENT_POLL_MS     750
#define ORIENT_BACKOFF_MS  2000
#define ORIENT_DEADLINE_MS 5000

typedef enum {
    ORIENT_INATTIVO = 0,
    ORIENT_ABILITA_POLICY,
    ORIENT_POLL
} OrientFase;

static AdbComando *ori_cliente;
static OrientFase ori_fase;
static bool ori_annullando;
static bool ori_ha_geometria;
static bool ori_policy_fatta;
static int ori_phys_w, ori_phys_h;
static unsigned ori_rotazione;
static ULONGLONG ori_avviato;
static ULONGLONG ori_prossimo;
static void (*ori_schermo_cb)(int, int);

void orientamento_schermo_callback(void (*callback)(int, int))
{
    ori_schermo_cb = callback;
}

void orientamento_notifica(int phys_w, int phys_h, unsigned rotazione)
{
    if (phys_w < 320 || phys_w > 8192 || phys_h < 320 || phys_h > 8192 ||
        rotazione > 3) {
        return;
    }
    ori_phys_w = phys_w;
    ori_phys_h = phys_h;
    ori_rotazione = rotazione;
    ori_ha_geometria = true;
}

bool orientamento_leggi_dumpsys(const char *testo, unsigned *rotazione)
{
    if (!testo || !rotazione) {
        return false;
    }
    const char *p = strstr(testo, "mCurrentRotation=ROTATION_");
    if (!p) {
        return false;
    }
    p += sizeof("mCurrentRotation=ROTATION_") - 1;
    char *fine = NULL;
    long gradi = strtol(p, &fine, 10);
    if (fine == p || (*fine && *fine != ' ' && *fine != '\t' &&
                      *fine != '\r' && *fine != '\n' && *fine != '}')) {
        return false;
    }
    switch (gradi) {
    case 0:   *rotazione = 0; return true;
    case 90:  *rotazione = 1; return true;
    case 180: *rotazione = 2; return true;
    case 270: *rotazione = 3; return true;
    default:  return false;
    }
}

static bool ferma_cliente(void)
{
    if (!ori_cliente) {
        ori_annullando = false;
        ori_fase = ORIENT_INATTIVO;
        return true;
    }
    ori_annullando = true;
    if (!adb_comando_chiudi(ori_cliente)) {
        return false;
    }
    ori_cliente = NULL;
    ori_annullando = false;
    ori_fase = ORIENT_INATTIVO;
    return true;
}

bool orientamento_reset(void)
{
    ori_ha_geometria = false;
    ori_policy_fatta = false;
    ori_phys_w = 0;
    ori_phys_h = 0;
    ori_rotazione = 0;
    ori_prossimo = 0;
    return ferma_cliente();
}

void orientamento_tick(const Config *c, bool vm_pronto, bool chiudendo)
{
    if (!c || !vm_pronto || chiudendo) {
        orientamento_reset();
        return;
    }
    /* Yield cleanly to any user/startup UI command so manual Rotate can never
     * race with an in-flight orientation poll. */
    if (comandi_in_corso() || !ori_ha_geometria) {
        if (ori_cliente || ori_annullando) {
            ferma_cliente();
        }
        ori_prossimo = GetTickCount64() + ORIENT_POLL_MS;
        return;
    }
    if (ori_annullando) {
        ferma_cliente();
        return;
    }

    ULONGLONG ora = GetTickCount64();
    if (!ori_cliente) {
        if (ori_prossimo && ora < ori_prossimo) {
            return;
        }
        if (!ori_policy_fatta) {
            ori_cliente = adb_comando_avvia(c, "wm fixed-to-user-rotation disabled");
            if (!ori_cliente) {
                ori_policy_fatta = true;
                ori_prossimo = ora + ORIENT_BACKOFF_MS;
                return;
            }
            ori_fase = ORIENT_ABILITA_POLICY;
            ori_avviato = ora;
            return;
        }
        ori_cliente = adb_comando_avvia(c, "dumpsys window displays | grep mCurrentRotation=");
        if (!ori_cliente) {
            ori_prossimo = ora + ORIENT_BACKOFF_MS;
            return;
        }
        ori_fase = ORIENT_POLL;
        ori_avviato = ora;
        return;
    }

    if (ora - ori_avviato >= ORIENT_DEADLINE_MS) {
        if (ori_fase == ORIENT_ABILITA_POLICY) {
            ori_policy_fatta = true;
            registro_riga(REG_GUSCIO, "rotation: app-orientation policy timed out");
        }
        ferma_cliente();
        ori_prossimo = ora + ORIENT_BACKOFF_MS;
        return;
    }

    char uscita[256] = {0};
    bool troncata = false;
    AdbSpegniStato stato = adb_comando_passo(ori_cliente, uscita, sizeof(uscita), &troncata);
    if (stato == ADB_SPEGNI_ATTESA) {
        return;
    }
    OrientFase fase_corrente = ori_fase;
    if (!ferma_cliente()) {
        return;
    }

    if (fase_corrente == ORIENT_ABILITA_POLICY) {
        ori_policy_fatta = true;
        if (stato == ADB_SPEGNI_OK) {
            registro_riga(REG_GUSCIO, "rotation: enabled app-requested orientation (fixed-to-user-rotation disabled)");
        } else {
            registro_riga(REG_GUSCIO, "rotation: could not disable fixed-to-user-rotation");
        }
        ori_prossimo = ora + ORIENT_POLL_MS;
        return;
    }

    if (stato != ADB_SPEGNI_OK || troncata) {
        ori_prossimo = ora + ORIENT_BACKOFF_MS;
        return;
    }

    unsigned osservata = 0;
    if (orientamento_leggi_dumpsys(uscita, &osservata) && osservata != ori_rotazione) {
        int w = 0, h = 0;
        bool verso_orizzontale = (osservata & 1)
            ? (ori_phys_w < ori_phys_h) : (ori_phys_w > ori_phys_h);
        dpi_ruota(ori_phys_w, ori_phys_h, verso_orizzontale, &w, &h);
        unsigned rotazione_host = (4 - osservata) % 4;
        if (tubo_risoluzione_ruotata(w, h, rotazione_host)) {
            ori_rotazione = osservata;
            if (ori_schermo_cb) {
                ori_schermo_cb(w, h);
            }
            registro_riga(REG_GUSCIO,
                          "rotation: followed app orientation mCurrentRotation=%u -> %dx%d",
                          osservata, w, h);
        } else {
            registro_riga(REG_GUSCIO,
                          "rotation: command pipe did not deliver app orientation %u",
                          osservata);
        }
    }
    ori_prossimo = ora + ORIENT_POLL_MS;
}
