/* SPDX-License-Identifier: GPL-2.0-only */
/* Isolated unit tests for app-requested orientation sync (orientation.c). */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "shell.h"

static unsigned checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

/* Minimal deterministic stubs for ADB, command queue, and pipe. */
struct AdbCliente { int dummy; };
static struct AdbCliente fake_cmd;
static char last_adb_cmd[128];
static int adb_starts, adb_closes;
static AdbSpegniStato next_step_state = ADB_SPEGNI_OK;
static char next_step_output[256];
static bool fake_commands_busy;
static int pipe_calls, cb_calls;
static int pipe_w, pipe_h, cb_w, cb_h;
static unsigned pipe_rot;
static bool pipe_ok = true;

bool comandi_in_corso(void) { return fake_commands_busy; }

AdbComando *adb_comando_avvia(const Config *c, const char *cmd)
{
    (void)c;
    adb_starts++;
    snprintf(last_adb_cmd, sizeof(last_adb_cmd), "%s", cmd ? cmd : "");
    return &fake_cmd;
}

AdbSpegniStato adb_comando_passo(AdbComando *cmd, char *out, int max, bool *trunc)
{
    (void)cmd;
    if (trunc) *trunc = false;
    if (out && max > 0) snprintf(out, (size_t)max, "%s", next_step_output);
    return next_step_state;
}

bool adb_comando_chiudi(AdbComando *cmd)
{
    (void)cmd;
    adb_closes++;
    return true;
}

bool tubo_risoluzione_ruotata(int w, int h, unsigned rot)
{
    pipe_calls++;
    pipe_w = w; pipe_h = h; pipe_rot = rot;
    return pipe_ok;
}

static void on_screen(int w, int h)
{
    cb_calls++;
    cb_w = w; cb_h = h;
}

#include "orientation.c"

static void test_parser(void)
{
    unsigned r = 99;
    CHECK(orientamento_leggi_dumpsys("      mCurrentRotation=ROTATION_0\n", &r) && r == 0);
    CHECK(orientamento_leggi_dumpsys("  mCurrentRotation=ROTATION_90\r\n", &r) && r == 1);
    CHECK(orientamento_leggi_dumpsys("foo mCurrentRotation=ROTATION_180 bar", &r) && r == 2);
    CHECK(orientamento_leggi_dumpsys("mCurrentRotation=ROTATION_270}", &r) && r == 3);
    CHECK(!orientamento_leggi_dumpsys(NULL, &r));
    CHECK(!orientamento_leggi_dumpsys("", &r));
    CHECK(!orientamento_leggi_dumpsys("mCurrentRotation=ROTATION_45", &r));
    CHECK(!orientamento_leggi_dumpsys("mCurrentRotation=ROTATION_900", &r));
    CHECK(!orientamento_leggi_dumpsys("mCurrentRotation=ROTATION_90x", &r));
    CHECK(!orientamento_leggi_dumpsys("mUserRotation=ROTATION_90", &r));
}

static void test_state_machine(void)
{
    Config c; config_default(&c);
    orientamento_schermo_callback(on_screen);
    orientamento_reset();

    /* Does nothing before initial geometry arrives. */
    orientamento_tick(&c, true, false);
    CHECK(adb_starts == 0);

    /* Initial portrait geometry: 1600x2560 at rotation 0. */
    orientamento_notifica(1600, 2560, 0);

    /* Yields while manual commands are busy. */
    fake_commands_busy = true;
    orientamento_tick(&c, true, false);
    CHECK(adb_starts == 0);
    fake_commands_busy = false;
    ori_prossimo = 0;

    /* Phase 1: disables fixed-to-user-rotation once. */
    orientamento_tick(&c, true, false);
    CHECK(adb_starts == 1);
    CHECK(strcmp(last_adb_cmd, "wm fixed-to-user-rotation disabled") == 0);
    next_step_state = ADB_SPEGNI_OK;
    next_step_output[0] = '\0';
    orientamento_tick(&c, true, false);
    CHECK(ori_policy_fatta);
    CHECK(adb_closes == 1);

    /* Phase 2: unchanged rotation -> no pipe call. */
    ori_prossimo = 0;
    orientamento_tick(&c, true, false);
    CHECK(adb_starts == 2);
    CHECK(strstr(last_adb_cmd, "mCurrentRotation=") != NULL);
    snprintf(next_step_output, sizeof(next_step_output), "      mCurrentRotation=ROTATION_0\n");
    orientamento_tick(&c, true, false);
    CHECK(pipe_calls == 0 && cb_calls == 0);

    /* App requests landscape (ROTATION_90 -> host rotation 3, 2560x1600). */
    ori_prossimo = 0;
    orientamento_tick(&c, true, false);
    snprintf(next_step_output, sizeof(next_step_output), "      mCurrentRotation=ROTATION_90\n");
    orientamento_tick(&c, true, false);
    CHECK(pipe_calls == 1 && pipe_w == 2560 && pipe_h == 1600 && pipe_rot == 3);
    CHECK(cb_calls == 1 && cb_w == 2560 && cb_h == 1600);

    /* Next poll still ROTATION_90 -> no duplicate pipe call. */
    ori_prossimo = 0;
    orientamento_tick(&c, true, false);
    orientamento_tick(&c, true, false);
    CHECK(pipe_calls == 1 && cb_calls == 1);

    /* App exits back to portrait (ROTATION_0 -> host rotation 0, 1600x2560). */
    ori_prossimo = 0;
    orientamento_tick(&c, true, false);
    snprintf(next_step_output, sizeof(next_step_output), "      mCurrentRotation=ROTATION_0\n");
    orientamento_tick(&c, true, false);
    CHECK(pipe_calls == 2 && pipe_w == 1600 && pipe_h == 2560 && pipe_rot == 0);
    CHECK(cb_calls == 2 && cb_w == 1600 && cb_h == 2560);

    /* If pipe fails, state is NOT updated so next poll retries. */
    pipe_ok = false;
    ori_prossimo = 0;
    orientamento_tick(&c, true, false);
    snprintf(next_step_output, sizeof(next_step_output), "      mCurrentRotation=ROTATION_270\n");
    orientamento_tick(&c, true, false);
    CHECK(pipe_calls == 3 && pipe_w == 2560 && pipe_h == 1600 && pipe_rot == 1);
    CHECK(cb_calls == 2 && ori_rotazione == 0);

    /* Manual command becoming busy cancels in-flight poll cleanly. */
    pipe_ok = true;
    ori_prossimo = 0;
    orientamento_tick(&c, true, false);
    CHECK(ori_cliente != NULL);
    fake_commands_busy = true;
    orientamento_tick(&c, true, false);
    CHECK(ori_cliente == NULL);
    fake_commands_busy = false;

    /* Reset on closing. */
    orientamento_tick(&c, true, true);
    CHECK(!ori_ha_geometria && !ori_policy_fatta);
}

int main(void)
{
    test_parser();
    test_state_machine();
    printf("test-orientation: %u su %u passati\n", checks - failures, checks);
    return failures ? 1 : 0;
}
