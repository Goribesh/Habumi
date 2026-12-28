/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* vm.c -- QEMU lifecycle: arguments, launch, retry, shutdown.
 *
 * WHY SHUTDOWN LIVES HERE rather than in its own file: it is one phase of the
 * lifecycle, changes alongside launch and retry, and separating it would mean
 * keeping two files in sync for one thing. */
#include <stdio.h>
#include <stdlib.h>    /* getenv and strtol, for WINQ_SND_BUFFER_US */
#include <string.h>
#include <windows.h>
#include "shell.h"

/* Arguments as ONE single string, with quoting decided by this file.
 *
 * THE BUG THIS AVOIDS, which the script we replace paid for: passing arguments
 * as an array, Start-Process joins them with spaces without quoting ones that
 * contain spaces, and QEMU got "printk.devkmsg=on" as a filename. Hand-quoting
 * inside an element is worse: the quotes end up in the value and the kernel
 * reads
 *     Kernel command line: "console=ttyAMA0 audit=0"
 * i.e., it does not configure the serial port and ignores all androidboot.*.
 * Symptom: a guest that looks hung and a window saying "Display output is not
 * active" -- neither line mentions quoting. */
/* This attempt's vCPU count may differ from config.txt.
 * Degrades after one timeout with no serial output or two timeouts at the same
 * normalized last line. The count does not identify the hang point (issue #3).
 * The fallback does not prove a WHPX bug and does not guarantee one CPU works. */
static int vm_vcpu_ora;

/* WHY THE KERNEL IS IN guest/images/ AND THE IMAGES IN guest/images/android/:
 * they are artifacts of two separate build chains. build-guest-kernel.sh
 * writes the kernel directly to guest/images/. build-all.ps1 writes the four
 * guest images (initrd, system, vendor, data) under guest/images/android/.
 * That split is not accidental: flattening them here without touching both
 * builds reintroduces the exact bug this file fixes. */
/* Text appended to the guest kernel command line, from WINQ_APPEND_EXTRA.
 * Empty if the variable is absent, leaving the product unchanged.
 *
 * WHY IT EXISTS. The initramfs already reads property overrides from the
 * command line as "winq.prop.<key>=<value>" and applies them with an in-place
 * sed -- the only way to change a ro.* property the image already sets, since
 * FIRST assignment wins and appending to build.prop does nothing: the file
 * changes and the property does not. But the shell built the command line
 * hardcoded, so that mechanism was only reachable from guest_console.py
 * scenarios, not a real session. Needed to measure
 * ro.surface_flinger.max_frame_buffer_acquired_buffers without rebuilding the
 * initramfs for every value.
 *
 * DIAGNOSTIC, NOT CONFIG: read from the environment and NOT config.txt on
 * purpose. Users must not accidentally paste arbitrary text into the kernel
 * command line; whoever measures exports a variable.
 *
 * DOUBLE QUOTES ARE REJECTED. The text goes INSIDE -append "..." on QEMU's
 * command line: a quote would close it halfway and turn the rest into a QEMU
 * option, failing with an error that does not name this variable. Better to
 * ignore the value and log it. */
static const char *vm_append_extra(void)
{
    /* No cache: called once per boot, not on a hot path, and without caching
     * tests can exercise both cases. */
    static char extra[512];
    const char *v = getenv("WINQ_APPEND_EXTRA");

    extra[0] = '\0';
    if (!v || !*v) {
        return extra;
    }
    if (strchr(v, '"')) {
        registro_riga(REG_GUSCIO, "WINQ_APPEND_EXTRA contains a double quote: "
                      "ignored, it would break the QEMU command line");
        return extra;
    }
    if (snprintf(extra, sizeof(extra), " %s", v) >= (int)sizeof(extra)) {
        registro_riga(REG_GUSCIO, "WINQ_APPEND_EXTRA is too long (max %d): "
                      "ignored", (int)sizeof(extra) - 2);
        extra[0] = '\0';
        return extra;
    }
    registro_riga(REG_GUSCIO, "kernel command line extended by "
                  "WINQ_APPEND_EXTRA:%s", extra);
    return extra;
}

int vm_argomenti(const Config *c, char *buf, int max)
{
    int n;
    /* THE AUDIO FRAGMENT, built separately because host buffer length can now
     * be changed externally FOR MEASUREMENT. Default stays 30000: shipped and
     * measured, not changed without a justifying measurement.
     *
     * WHY REOPEN SOMETHING ALREADY DISCARDED. A 200 ms buffer with 5 ms timer
     * had been tried and rejected (63% zero samples, more than twice as bad)
     * with the explanation "a LARGE host buffer starves the guest" -- see the
     * table below. That test changed TWO variables at once, and above all
     * measured a guest whose virtio-snd driver behaved differently: on
     * 03/08/2026 the driver was fixed to call snd_pcm_period_elapsed once per
     * period with a reported position advancing one period at a time. The
     * mechanism behind the rejection is gone, so it must be re-measured.
     *
     * Reason to retry, with numbers: the write-delay tail into the HAL
     * measured on 03/08/2026 is 61.6 ms (mean 0.027, std 4.68) vs. a 30 ms
     * buffer. A delay longer than the buffer causes silence, counted as 12
     * dropouts in 30 s audible in headphones.
     *
     * Timer stays at 2500 us: change one variable at a time. */
    static char audio_frammento[192];
    long buffer_us = 30000;
    const char *immagine;
    const char *dati;

    /* Image pair depends on the variant and comes from variants.c's table
     * instead of being hardcoded here: see var_percorsi in variants.h.
     * vendor.img stays fixed below, shared by both variants, because all
     * project customizations travel in the initramfs. The log line compensates
     * for the asymmetric names -- vanilla is system.img with no suffix -- and
     * is the only way to see at a glance which variant and files boot. */
    var_percorsi(c->variante, &immagine, &dati);
    registro_riga(REG_GUSCIO, "variant %s: %s + %s",
                  var_testo(c->variante), immagine, dati);

    {
        const char *v = getenv("WINQ_SND_BUFFER_US");

        if (v && *v) {
            long q = strtol(v, NULL, 10);

            /* Out of range: IGNORE and keep default, like config.c: an absurd
             * value must not prevent startup. */
            if (q >= 5000 && q <= 500000) {
                buffer_us = q;
            }
        }
    }

    if (c->audio) {
        snprintf(audio_frammento, sizeof(audio_frammento),
                 " -audiodev dsound,id=a0,out.fixed-settings=off"
                 ",out.buffer-length=%ld,timer-period=2500"
                 " -device virtio-sound-pci,audiodev=a0", buffer_us);
    } else {
        audio_frammento[0] = '\0';
    }

    n = snprintf(buf, (size_t)max,
        /* -smp comes from vm_vcpu_ora, NOT c->vcpu: retries halve it when the
         * previous attempt produced no serial output. See vm_vcpu_ora. */
        "-M virt -accel whpx -cpu host -m %d -smp %d "
        "-kernel guest/images/kernel-guest-arm64 "
        "-initrd guest/images/android/initramfs.img "
        "-append \"console=ttyAMA0 printk.devkmsg=on "
        "androidboot.hardware=waydroid androidboot.selinux=permissive audit=0%s\" "
        "-drive file=%s,format=raw,if=virtio,readonly=on "
        "-drive file=guest/images/android/vendor.img,format=raw,if=virtio,readonly=on "
        "-drive file=%s,format=raw,if=virtio,"
        "cache=writeback,aio=threads "
        /* id=gpu0 and both display=gpu0 are not cosmetic: they bind keyboard
         * and multitouch to THIS console, the only thing stopping the mouse
         * below from stealing touch events. The mouse intentionally has NO
         * display: that is how it receives scroll wheel events, which winq
         * sends with sender NULL. Full mechanism in winq_rotella's comment in
         * ui/winq-input.c. */
        "-device virtio-gpu-gl-pci,venus=on,blob=on,hostmem=256M,"
        "xres=%d,yres=%d,id=gpu0 "
        "-device virtio-keyboard-pci,display=gpu0 "
        "-device virtio-multitouch-pci,display=gpu0 "
        "-device virtio-mouse-pci "
        "-netdev user,id=n0,hostfwd=tcp:127.0.0.1:%d-:5555 "
        "-device virtio-net-pci,netdev=n0 "
        "-display winq,gl=on "
        "-serial file:guest/logs/serial.log "
        "-monitor none%s",
        c->memoria, vm_vcpu_ora > 0 ? vm_vcpu_ora : c->vcpu,
        vm_append_extra(),
        immagine, dati, c->larghezza, c->altezza,
        c->porta_adb,
        /* ALL THREE AUDIO OPTIONS ARE MEASURED, and the root cause is one:
         * THE GUEST OPENS PCM WITH A 21 ms BUFFER (period_size 256 frames,
         * buffer_size 1024, read from
         * /proc/asound/card0/pcm0p/sub0/hw_params). Within that window the
         * host must return completions, otherwise the guest stalls with hw_ptr
         * frozen and DirectSound replays the chunk it holds -- the "repeating
         * sound" the user heard, not stutter.
         *
         *   out.fixed-settings=off  without it, QEMU opens at fixed 44100 and
         *                           resamples guest 48000 on every frame
         *   out.buffer-length=30000 30 ms host buffer, close to the guest's
         *                           21 ms: SMALL, not large
         *   timer-period=2500       poll the queue every 2.5 ms instead of 10
         *
         * Measured, zero-sample rate on the Windows meter with a continuous
         * tone (100 samples, one every 100 ms):
         *   before                                        37%  peak 0.0249
         *   fixed-settings=off only                       14%       0.0360
         *   fixed-settings=off + 30 ms buffer + 2.5 ms     0%       0.0425
         * Tried and DISCARDED with the same measurement: 200 ms buffer with
         * 5 ms timer (63%, more than twice as bad -- a LARGE host buffer
         * starves the guest) and sdl backend (42%). Table in app/SHELL.md. */
        audio_frammento);

    if (n < 0 || n >= max) {
        return 0;
    }
    return n;
}

/* ONE pointing device on purpose: with two, Android merges them into one
 * logical entry because virtio devices carry no distinct identifiers, leaving
 * two mappers on the same device. Measured symptom: moving cursor, clicks
 * landing at the center.
 *
 * Multitouch rather than mouse because the display is winq: virtio-mouse
 * declares MASK_BTN but not MASK_MTT, and qemu_input_find_handler SILENTLY
 * drops events with no target (ui/input.c:101-122). With the wrong device the
 * guest gets BTN_TOUCH but NO coordinates: Android knows a finger is down but
 * not where. Measured: 398 events delivered to virtio-mouse-device, zero to
 * the missing multitouch. */

/* Only files that do NOT depend on the variant: no system or data image here.
 * var_percorsi picks those in vm_file_necessario below based on the variant
 * passed in.
 *
 * BEFORE this selector both images were hardcoded in this array to vanilla
 * (system.img, data.img), the only variant that existed. With a second Android
 * that hardcoding diverges from what vm_argomenti actually passes to QEMU as
 * soon as gapps is active: vm_verifica_file would check the wrong pair, looking
 * for vanilla even when gapps must boot (and vice versa) -- see the review
 * that caught this bug in the task report. */
static const char *vm_necessari_fissi[] = {
    "guest/images/kernel-guest-arm64",
    "guest/images/android/initramfs.img",
    "guest/images/android/vendor.img",
    "runtime/bin/habumi-qemu.exe",
};

/* SINGLE source of truth for the required files list: vm_verifica_file walks
 * it via this function instead of reading an array directly, and tests do the
 * same to verify agreement with vm_argomenti. Indices past vm_necessari_fissi
 * are the TWO images of the given variant -- system and data, in that order --
 * from var_percorsi, the SAME function vm_argomenti calls to pick what QEMU
 * gets. That binds both lists together so they can no longer diverge like two
 * separately hardcoded copies could. */
const char *vm_file_necessario(VarNome variante, int indice)
{
    const int n_fissi = (int)(sizeof(vm_necessari_fissi) /
                              sizeof(vm_necessari_fissi[0]));

    if (indice < 0) {
        return NULL;
    }
    if (indice < n_fissi) {
        return vm_necessari_fissi[indice];
    }
    if (indice == n_fissi || indice == n_fissi + 1) {
        const char *immagine;
        const char *dati;

        var_percorsi(variante, &immagine, &dati);
        return (indice == n_fissi) ? immagine : dati;
    }
    return NULL;
}

bool vm_verifica_file(const Config *c, char *mancante, int max)
{
    int i;
    const char *percorso;

    for (i = 0; (percorso = vm_file_necessario(c->variante, i)) != NULL; i++) {
        if (GetFileAttributesA(percorso) == INVALID_FILE_ATTRIBUTES) {
            snprintf(mancante, (size_t)max, "%s", percorso);
            return false;
        }
    }
    /* adb.exe lives next to the executable, not in the project folder.
     * adb_percorso is the SAME function adb.c uses to reach adb: previously
     * there was a second copy of this logic here, WITHOUT the branch clearing
     * the buffer when GetModuleFileNameA returns a path with no backslash. The
     * two copies had already diverged: two ways of building the same path are
     * two things to keep in sync, and we do not need two. */
    {
        char adb[MAX_PATH];

        adb_percorso(adb, sizeof(adb));
        if (GetFileAttributesA(adb) == INVALID_FILE_ATTRIBUTES) {
            snprintf(mancante, (size_t)max, "%s", adb);
            return false;
        }
    }
    return true;
}

/* --- lifecycle ----------------------------------------------------------
 *
 * WHY A TIMER-DRIVEN STATE MACHINE rather than a sequence with waits. Boot
 * takes a hundred seconds: a blocking sequence would freeze the window the
 * whole time, the exact bug the shell exists to fix -- today nothing shows
 * and a slow boot looks like a broken one. */

static const Config *vm_c;
static HANDLE vm_processo;
static HANDLE vm_stderr_lettura;
static HANDLE vm_thread_stderr;
static AdbSpegnimento *vm_adb_spegni;
static AdbPreparazione *vm_adb_pronto;
static bool vm_adb_spegni_avviato;
/* THE JOB QEMU IS ATTACHED TO. See vm_aggancia_al_job: this is what kills QEMU
 * along with the shell even when the shell has no chance to ask. Kept open for
 * the lifetime of the process on purpose -- closing it kills the VM. */
static HANDLE vm_job;
static VmStato vm_s;
static DWORD vm_ora_stato;      /* truncated GetTickCount64: ms suffice */
static int vm_tentativo;
/* How many attempts ended because QEMU EXITED IMMEDIATELY instead of the
 * kernel showing no signs of life. Two different bugs the final verdict used
 * to mix up: see VM_AVVIA below. */
static int vm_usciti_subito;
/* How many serial lines were SUPPRESSED as repeated OMX HAL lookups. See
 * vm_riga_omx below: counted so we can report it rather than silently dropping
 * lines. */
static unsigned long vm_omx_soppresse;
static unsigned long vm_omx_dette;

static FILE *vm_seriale;
static long vm_seriale_pos;
static DWORD vm_ora_spegni;
static DWORD vm_ora_ultima_adb;  /* last asynchronous boot check; retries are spaced by 2 s */
/* When the last serial line arrived. Distinguishes a slow kernel from a
 * hung one: see the threshold comment below. */
static DWORD vm_ora_ultima_riga;
/* SIXTEEN SECONDS WAS THE GRACE MINIMUM, no longer the verdict.
 *
 * Previously the guard checked a fixed-deadline COUNT: at 16 s, fewer than
 * 200 lines meant "hung". The old comment justified it like this: a healthy
 * boot clears 300 lines in ten seconds, a hung one stays under fifty. Between
 * the two lay a case nobody foresaw, from the first report on non-dev
 * hardware: simply a SLOWER machine. A Surface Pro 12" with Snapdragon X Plus
 * produced 119 lines in 16 s -- and kept climbing, getting further on every
 * attempt. The kernel was fine: WE were killing it, and blaming a vCPU race
 * that had nothing to do with it.
 *
 * THE RIGHT CRITERION IS PROGRESS, NOT COUNT. As long as lines arrive the
 * kernel is alive, and how slow it runs is none of our business; it is hung
 * when serial goes SILENT. Hence the three thresholds: a grace period before
 * judging, a silence defining failure, and a cap so a live-but-inconclusive
 * boot does not wait forever.
 *
 * The cap is intentionally generous: someone on a slow machine prefers waiting
 * two minutes over being lied to in sixteen seconds. */
/* THE THREE NUMBERS, AND WHY THEY CHANGED (issue #1, three Surface Pro 12"
 * with Snapdragon X Plus). They were 16000, 8000, and 120000, tuned on this
 * machine where the kernel's first line arrives in 0.2 s. On those three it
 * arrives in FIFTEEN AND A HALF SECONDS, and the two small numbers landed
 * right on top of normal behavior:
 *
 *   MEASURED from their logs, time from QEMU launch to first line:
 *     roklipni  attempt 2   15.6 s   <- survived by 400 ms
 *     easysynth attempt 1   16.0 s   <- right on the deadline
 *   and every attempt the shell reported as "0 serial lines" was killed right
 *   as 16 s expired, BEFORE the kernel could speak.
 *
 * The "non-deterministic" fault was that: a race between the kernel's first
 * printk and our stopwatch. Sometimes 15.6 and it passed, sometimes 16.1 and
 * it died -- and the verdict blamed a secondary-vCPU race under WHPX that
 * never existed. PROOF it did not exist: on those machines the kernel boots
 * with SIX vCPUs when allowed to speak.
 *
 *   MEASURED silence inside a HEALTHY boot on those machines:
 *     gaps between consecutive lines, boot reaching Android userspace:
 *       8.5  9.8  9.9  11.3  12.3 s
 *   Five silences over 8 s in a healthy boot. With VM_KERNEL_SILENZIO_MS at
 *   8000, surviving depended on WHERE the gap fell: hit one before line 200
 *   and you were killed, hit it after and you passed. Not a guard, a coin
 *   flip.
 *
 * WHY GENEROUS FIXED THRESHOLDS INSTEAD OF AN ADAPTIVE ONE. First idea was
 * deriving the budget from the observed pace -- four times the largest gap
 * seen so far. Measurements vetoed it: in the first 162 lines the max gap is
 * 2.3 s on one machine and 2.4 s on the other, so the budget would stop at
 * ~9 s, and later that same healthy boot produces a 12.3 s gap. The tail of
 * the distribution cannot be predicted from earlier samples, and a guard that
 * guesses right only sometimes is the one we already had.
 *
 * The cost of generosity is asymmetric and in our favor: a TRULY dead guest
 * prints nothing ever, so waiting changes only how long it takes to say so.
 * A slow guest instead gets killed, giving the user a false diagnosis for a
 * bug they do not have. A minute lost in the rare case is worth not lying in
 * the common case. */
#define VM_ATTESA_KERNEL_MS      60000    /* minimum before judging:
                                             16.0 s measured with 4x margin */
#define VM_KERNEL_SILENZIO_MS    45000    /* silent serial this long = hung:
                                             12.3 s measured with 3.6x margin */
#define VM_KERNEL_TETTO_MS      300000    /* alive but never arriving: give up.
                                             On a machine 40x slower, userspace
                                             arrives past the old two minutes */
#define VM_RIGHE_SANE         200
#define VM_ATTESA_ANDROID_MS  120000
/* TWENTY THOUSAND, not thirty: winq (qemu/ui-winq/winq-window.c,
 * winq_arma_scadenza_chiusura) arms its OWN 30000 ms deadline on WM_CLOSE and
 * forces qmp_quit() if the shell has not finished by then. The shell arms its
 * deadline (vm_ora_spegni in vm_avvia_spegnimento) about 500 ms LATER: that
 * is the timer period main.c uses to notice the named event winq signaled
 * (FIN_TIMER = 500 ms in window.c). With the SAME value in both deadlines,
 * winq's ALWAYS fires first, and the shell sees QEMU exit from winq's forced
 * qmp_quit and mistakes it for a clean exit: it logs "Android shut down and
 * QEMU exited on its own" (see VM_SPEGNIMENTO below) for what was actually a
 * FORCED exit, while "FORCING. The data partition may not have been closed
 * cleanly." stays UNREACHABLE on this path -- two opposite messages for the
 * same event depending on which window closed first. At 20000 the shell
 * always reports the failure, being the one that really knows (it saw
 * vm_viva() stay true). 4x margin on the 4485 ms measured for a full clean
 * shutdown (Task 6). If a future edit changes EITHER deadline, change the
 * other too to keep this margin, or the bug above returns. */
#define VM_SPEGNIMENTO_MS     20000

static DWORD vm_adesso(void)
{
    return (DWORD)GetTickCount64();
}

static void vm_vai(VmStato nuovo)
{
    vm_s = nuovo;
    vm_ora_stato = vm_adesso();
    /* Restart the silence clock along with the state. Without this, attempt
     * two would inherit the timestamp of attempt one's last line and be
     * declared silent before it could say anything. */
    vm_ora_ultima_riga = vm_ora_stato;
}

/* The thread draining QEMU's stderr.
 *
 * MANDATORY, not convenient: an undrained pipe fills up and BLOCKS the writer,
 * i.e., QEMU. stderr goes to a pipe rather than a file -- unlike the script --
 * so it can be displayed live instead of afterward. */
static DWORD WINAPI vm_thread_stderr_corpo(LPVOID p)
{
    HANDLE h = (HANDLE)p;
    char pezzo[1024];
    char riga[512];
    int in_riga = 0;
    DWORD letti;

    while (ReadFile(h, pezzo, sizeof(pezzo), &letti, NULL) && letti) {
        DWORD i;

        for (i = 0; i < letti; i++) {
            if (pezzo[i] == '\n' || in_riga >= (int)sizeof(riga) - 1) {
                riga[in_riga] = '\0';
                if (in_riga) {
                    registro_riga(REG_QEMU, "%s", riga);
                }
                in_riga = 0;
            } else if (pezzo[i] != '\r') {
                riga[in_riga++] = pezzo[i];
            }
        }
    }
    if (in_riga) {
        riga[in_riga] = '\0';
        registro_riga(REG_QEMU, "%s", riga);
    }
    return 0;
}

/* Counts serial lines produced so far and flushes new ones into the log.
 *
 * SERIAL STAYS A FILE and is tailed because QEMU's "pipe:" backend on Windows
 * uses named pipes and is finicky. Keeping it simple here costs nothing. */
/* Is this line one of the repeated OMX HAL lookups?
 *
 * WHAT HAPPENS, measured on 10/08 on a fresh install: mediaserver calls
 * getService() on android.hardware.media.omx@1.0::IOmxStore, hwservicemanager
 * asks init to start it, init cannot find it and writes to serial,
 * HidlServiceManagement waits one second and RETRIES. Forever: 431 attempts in
 * seven minutes, 20% of the serial log.
 *
 * WHY NOT FIX AT THE ROOT. The OMX HAL does not exist in this vendor.img -- no
 * binary in /vendor/bin/hw/, no .rc -- because Waydroid's arm64_only image is
 * Codec2-only, the right path on Android 13. It is not a bug and not ours:
 * codecs work, media.swcodec runs, and mediaserver burns 0.0% CPU waiting. The
 * only way to remove the cause would be stopping a system service from looking
 * for what it looks for, over a harmless condition.
 *
 * WHY FILTER IT ANYWAY. A log where one line in five means nothing is not a
 * tool: six months from now someone will hunt a real bug in there. Still, the
 * filter COUNTS and REPORTS (see the summary line in vm_segui_seriale), so it
 * hides nothing: it says how many it dropped.
 *
 * Match is on the exact service name, not "omx": any other message mentioning
 * OMX must still appear. */
static bool vm_riga_omx(const char *riga)
{
    return strstr(riga, "android.hardware.media.omx@1.0::IOmxStore") != NULL &&
           (strstr(riga, "Could not find") != NULL ||
            strstr(riga, "ctl.interface_start") != NULL);
}

/* Issue #3: SMP lines vary with CPU count. To compare the final point we
 * strip only the printk timestamp and, for initcall_debug, offset and PID. An
 * identical line remains a hint, not proof of a WHPX defect. */
static char vm_punto_seriale[512];
static char vm_punto_blocco_prec[512];
static int vm_cpu_blocco_prec;
static bool vm_blocco_silenzio;
static bool vm_seriale_frammento;

static void vm_punto_normalizza(const char *riga, char *out, size_t cap)
{
    const char *p = riga, *fine;
    size_t n;
    if (!cap) { return; }
    out[0] = 0;
    if (*p == '[') {
        const char *q = p + 1;
        bool cifra = false;
        while ((*q >= '0' && *q <= '9') || *q == ' ' || *q == '.') {
            if (*q >= '0' && *q <= '9') { cifra = true; }
            q++;
        }
        if (cifra && *q == ']') { p = q + 1; }
    }
    while (*p == ' ' || *p == '\t') { p++; }
    fine = p + strlen(p);
    while (fine > p && (fine[-1] == '\r' || fine[-1] == '\n' ||
                        fine[-1] == ' ' || fine[-1] == '\t')) { fine--; }
    if (!strncmp(p, "calling ", 8)) {
        const char *q = p + 8;
        while ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') ||
               (*q >= '0' && *q <= '9') || *q == '_') { q++; }
        if (q > p + 8 && *q == '+') { fine = q; }
    }
    n = (size_t)(fine - p);
    /* Do not compare truncated prefixes: they could hide the difference. */
    if (n >= cap) { return; }
    memcpy(out, p, n);
    out[n] = 0;
}

static int vm_riprova_vcpu(int cpu, int righe, bool silenzio,
                           const char *punto, const char *precedente,
                           int cpu_precedente)
{
    if (cpu <= 1 || !silenzio) { return cpu; }
    if (righe == 0 || (cpu == cpu_precedente && punto[0] &&
                      !strcmp(punto, precedente))) { return cpu / 2; }
    return cpu;
}

static int vm_segui_seriale(void)
{
    char riga[512];
    int righe = 0;

    if (!vm_seriale) {
        vm_seriale = fopen("guest/logs/serial.log", "rb");
        /* This file stays open for the whole session, and the shell launches
         * QEMU and adb with bInheritHandles: without this line the adb server
         * inherits a copy, detaches, outlives the shell, and the next session
         * can neither rotate nor delete the serial log. See
         * archivio_non_ereditare in shell.h: measured. */
        archivio_non_ereditare(vm_seriale);
        if (!vm_seriale) {
            return 0;
        }
        vm_seriale_pos = 0;
    }
    fseek(vm_seriale, vm_seriale_pos, SEEK_SET);
    while (fgets(riga, sizeof(riga), vm_seriale)) {
        size_t l = strlen(riga);

        if (l == sizeof(riga) - 1 && riga[l - 1] != '\n') {
            /* Buffer filled WITHOUT seeing a newline: two possible cases, and
             * we must distinguish them because one stalls counting forever.
             * Peek whether anything follows these 511 bytes (fgetc/ungetc,
             * without consuming if absent). */
            long pos_dopo = ftell(vm_seriale);
            int prossimo = fgetc(vm_seriale);

            if (prossimo == EOF) {
                /* Nothing past what fgets already read: QEMU is genuinely
                 * still writing this line. Stop WITHOUT advancing
                 * vm_seriale_pos so the next turn re-reads the same prefix and
                 * sees the rest once it arrives -- the only case where
                 * stopping without consuming is right. */
                break;
            }
            /* More follows: the line is GENUINELY longer than the 511-char
             * buffer, not merely "still being written". Re-reading it forever
             * from the same vm_seriale_pos would permanently freeze line
             * counting right inside VM_ATTESA_KERNEL, which decides whether
             * the kernel is healthy: a healthy boot would be called hung. In
             * real logs the longest line seen so far is ~333 chars (under
             * 511), but a panic or verbose SELinux dump can exceed it. CONSUME
             * the fragment: push back the peeked byte, log it as TRUNCATED
             * (do not drop it, to keep what it says), and advance
             * vm_seriale_pos so the next turn moves on. */
            ungetc(prossimo, vm_seriale);
            vm_seriale_frammento = true;
            vm_punto_seriale[0] = 0;
            registro_riga(REG_GUEST, "%s...(line truncated, over 511 characters)",
                          riga);
            vm_seriale_pos = pos_dopo;
            righe++;
            continue;
        }
        if (l && riga[l - 1] != '\n') {
            /* Incomplete line shorter than buffer: unambiguous, fgets can only
             * stop like this at EOF. QEMU is still writing. Wait for rest. */
            break;
        }
        riga[l - 1] = '\0';
        if (!vm_seriale_frammento) {
            vm_punto_normalizza(riga, vm_punto_seriale,
                                sizeof(vm_punto_seriale));
        }
        vm_seriale_frammento = false;
        if (vm_riga_omx(riga)) {
            /* Suppress, but COUNT as a seen line: the count feeds the boot
             * guard (VM_RIGHE_SANE), and omitting lines from the count would
             * make a talking guest look hung. */
            vm_omx_soppresse++;
            /* Always show the first, then summarize every hundred: readers
             * should know the phenomenon exists without seeing it four hundred
             * times. */
            if (vm_omx_soppresse == 1) {
                registro_riga(REG_GUSCIO, "the guest keeps looking for the OMX "
                              "media HAL, which this vendor image does not "
                              "ship (it is Codec2-only). Harmless: codecs work "
                              "through Codec2. These lines are suppressed from "
                              "here on and counted.");
                vm_omx_dette = 1;
            } else if (vm_omx_soppresse - vm_omx_dette >= 100) {
                registro_riga(REG_GUSCIO, "OMX HAL lookups suppressed so far: "
                              "%lu", vm_omx_soppresse);
                vm_omx_dette = vm_omx_soppresse;
            }
            vm_seriale_pos = ftell(vm_seriale);
            righe++;
            continue;
        }
        registro_riga(REG_GUEST, "%s", riga);
        vm_seriale_pos = ftell(vm_seriale);
        righe++;
    }
    return righe;
}

static int vm_righe_totali;
/* Total lines at the last two-minute report, and how many reports have been
 * emitted so far. They distinguish "alive and slow" from "stuck": see
 * VM_ATTESA_ANDROID. -1 = nothing reported yet. */
static int vm_righe_dette_android = -1;
static int vm_dichiarazioni_android;

int vm_righe_nuove(int totali, int dette)
{
    /* On the first report there is no baseline and the total applies: if even
     * one line arrived during two minutes waiting for Android, the guest is
     * talking. */
    if (dette < 0) {
        return totali;
    }
    /* Never negative. The total does not decrease within an attempt, but a
     * future caller resetting the count without resetting `dette` would get a
     * negative number, silencing the "alive and slow" branch right when the
     * guest starts over. */
    if (totali < dette) {
        return 0;
    }
    return totali - dette;
}

/* Attaches QEMU to a job that kills it when the shell dies.
 *
 * THE BUG THIS CLOSES, measured: force-killing Habumi.exe -- Stop-Process,
 * Task Manager, a crash -- leaves habumi-qemu.exe ALIVE. That bug bit four+
 * times in the field, with symptoms unlike the cause: the orphan holds 15555,
 * holds the inherited clipboard socket (see clipboard.c), and holds
 * guest/logs/serial.log open, so the next shell cannot rotate it and counts a
 * previous boot's lines as its own.
 *
 * WHY A JOB AND NOT MORE CARE AT SHUTDOWN. vm_uccidi already does the right
 * thing when it runs. The losing case is when the shell runs NOTHING:
 * TerminateProcess on the shell invokes no code, so no shutdown sequence,
 * however careful, can cover it. JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE hands the
 * work to the kernel: when the last job handle closes -- and Windows always
 * closes handles on process death, however it died -- the kernel kills
 * everything in the job.
 *
 * QEMU is created SUSPENDED and resumed after attachment: between
 * CreateProcess and AssignProcessToJobObject there is a window where it is
 * already running, and a shell dying right there would still leave an orphan.
 *
 * If attachment fails we proceed anyway: the VM still starts, and a shell
 * refusing to start would be worse than the orphan it prevents. Still, log it,
 * because the resulting orphan never names the cause. */
static void vm_aggancia_al_job(HANDLE processo)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limiti;

    if (!vm_job) {
        /* NON-inheritable handle (CreateJobObject with NULL attributes): if
         * QEMU inherited a copy, the last handle would not close on shell
         * death and the job would kill nobody -- the exact case we cover. */
        vm_job = CreateJobObjectA(NULL, NULL);
        if (!vm_job) {
            registro_riga(REG_GUSCIO, "cannot create the job object (%lu): if "
                          "this shell is killed, QEMU may survive it",
                          GetLastError());
            return;
        }
        memset(&limiti, 0, sizeof(limiti));
        limiti.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(vm_job, JobObjectExtendedLimitInformation,
                                     &limiti, sizeof(limiti))) {
            registro_riga(REG_GUSCIO, "cannot set kill-on-close on the job "
                          "(%lu): if this shell is killed, QEMU may survive it",
                          GetLastError());
            CloseHandle(vm_job);
            vm_job = NULL;
            return;
        }
    }
    if (!AssignProcessToJobObject(vm_job, processo)) {
        registro_riga(REG_GUSCIO, "cannot put QEMU in the job (%lu): if this "
                      "shell is killed, QEMU may survive it", GetLastError());
    }
}

static bool vm_lancia(void)
{
    char argomenti[4096];
    char riga[4600];
    SECURITY_ATTRIBUTES sa = {0};
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    HANDLE scrivi = NULL;

    if (!comandi_annulla()) {
        registro_riga(REG_GUSCIO, "Refusing to start QEMU while Android controls are still stopping");
        return false;
    }
    if (vm_adb_pronto) {
        if (!adb_pronto_chiudi(vm_adb_pronto)) {
            registro_riga(REG_GUSCIO, "Refusing to start QEMU while the previous boot check is still ending");
            return false;
        }
        vm_adb_pronto = NULL;
    }
    if (vm_adb_spegni) {
        if (!adb_spegni_chiudi(vm_adb_spegni)) {
            registro_riga(REG_GUSCIO, "Refusing to start QEMU while the previous shutdown client is still ending");
            return false;
        }
        vm_adb_spegni = NULL;
    }
    if (!vm_argomenti(vm_c, argomenti, sizeof(argomenti))) {
        registro_riga(REG_GUSCIO, "the arguments do not fit the buffer: this is a "
                                  "defect of the shell, not of the configuration");
        return false;
    }
    snprintf(riga, sizeof(riga), "runtime\\bin\\habumi-qemu.exe %s", argomenti);

    /* The reader belongs to the shell and outlives VM shutdown. Close it
     * before rotating: on Windows fopen does not share DELETE, so on variant
     * switch the shell itself was locking the log. Being non-inheritable
     * prevents copies in children, not this handle of ours. */
    if (vm_seriale) {
        fclose(vm_seriale);
        vm_seriale = NULL;
    }

    /* The ACTIVE serial log must start clean on every attempt: a stale log
     * would count a previous boot's lines and call a hung kernel healthy. That
     * bug already happened reading a two-hour-old boot_completed as fresh.
     *
     * BUT DELETING IT DESTROYED EVIDENCE. On 04/08/2026 system_server died
     * during an install, and the kernel line naming the right pid was lost on
     * the next reboot: only lines copied by hand before rebooting survived.
     * With a bug occurring once every few hours, each lost occurrence costs a
     * full reproduction. So we MOVE instead of deleting, keeping the property
     * above intact since the active file is gone anyway. */
    {
        SYSTEMTIME ora;

        GetLocalTime(&ora);
        if (archivio_ruota("guest/logs/serial.log", ARCH_CARTELLA,
                           "serial", ARCH_QUANTI, &ora)) {
            registro_riga(REG_GUSCIO, "the previous run's serial log is in "
                          "%s (%d are kept)", ARCH_CARTELLA, ARCH_QUANTI);
        }
        /* THE GATE: the ACTIVE file must be gone.
         *
         * Checking the return value is not enough. archivio_ruota returns
         * false when there was nothing to rotate too (normal on first launch);
         * and when moving fails it deletes, which would settle it -- but if
         * someone HOLDS that file open deletion fails as well, returning false
         * while leaving it behind. The caller could not tell those apart.
         *
         * MEASURED: with an orphaned habumi-qemu.exe alive, moving fails with
         * sharing violation ("in use by another process"), and deleting fails
         * the same way. The shell launched, opened the old log from the top,
         * and logged "the kernel started (2144 serial lines)" counting a
         * previous session's lines: the EXACT OPPOSITE verdict, on a boot
         * that never started.
         *
         * Better not to start than to start and judge on someone else's data.
         * The message names the real cause because the symptom does not: the
         * reader sees a VM that will not start, not a leftover process. */
        if (GetFileAttributesA("guest/logs/serial.log") !=
            INVALID_FILE_ATTRIBUTES) {
            /* TWO LINES, NOT ONE: registro_riga silently truncates at 256
             * bytes including prefix. A message cut off halfway through
             * naming the cause is almost worse than having none. */
            registro_riga(REG_GUSCIO, "the active serial log could not be "
                          "rotated nor deleted: something still holds "
                          "guest/logs/serial.log open.");
            registro_riga(REG_GUSCIO, "Refusing to start with a stale serial "
                          "log. The shell's reader is closed; another "
                          "process may still hold the file. Close that "
                          "process and try again.");
            return false;
        }
    }
    vm_righe_totali = 0;
    vm_punto_seriale[0] = 0;
    vm_blocco_silenzio = false;
    vm_seriale_frammento = false;
    /* Also clear here, not only inside VM_ATTESA_ANDROID: so the first
     * adb_pronto check in that state fires immediately instead of waiting a
     * leftover 2 s from a previous unrelated attempt. */
    vm_ora_ultima_adb = 0;

    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&vm_stderr_lettura, &scrivi, &sa, 0)) {
        registro_riga(REG_GUSCIO, "CreatePipe for stderr failed (%lu)",
                      GetLastError());
        return false;
    }
    SetHandleInformation(vm_stderr_lettura, HANDLE_FLAG_INHERIT, 0);

    /* WINQ_GL for the child. Set in OUR environment because the child inherits
     * it: CreateProcess with lpEnvironment NULL passes the caller's
     * environment. Building an environment block by hand for one variable
     * would be more code with no gain, since the shell uses no others. */
    SetEnvironmentVariableA("WINQ_GL", vm_c->gl);

    /* MESA_WGL_NO_FLUSH_WAIT for the child, same path as WINQ_GL above. Read
     * by OUR opengl32.dll (Mesa 26.2.0 + patches in research/mesa-patches/),
     * so it applies only on the wgl path: on ANGLE nothing checks it, and
     * setting it does nothing.
     *
     * WHO DECIDES, and why config does not always win. If the variable is
     * ALREADY in the environment, leave it alone: that is the lever for A/B
     * runs (guest/scripts/ab-no-flush-wait.sh pits both arms against each
     * other that way), and overwriting it would turn the experiment into two
     * identical runs -- the worst way to err, producing numbers instead of an
     * error. Same discipline as WINQ_HZ below, which the shell sets only when
     * config is explicit. To keep the wait permanently set gl_flush_wait=yes
     * in config.txt; for a single run export the variable and the shell steps
     * aside while logging it. */
    SetEnvironmentVariableA("WINQ_GL_FLUSH_WAIT",
                            vm_c->gl_attesa_flush ? "yes" : "no");

    /* We NO LONGER set MESA_WGL_NO_FLUSH_WAIT.
     *
     * WHAT CHANGED ON 13/08/2026. That variable altered GL semantics inside
     * Mesa for everyone in the process, the wrong way to ask for something the
     * spec provides: now winq requests WGL_CONTEXT_RELEASE_BEHAVIOR_NONE_ARB
     * via wglCreateContextAttribsARB (WGL_ARB_context_flush_control, in our
     * opengl32.dll), affecting ONLY contexts requesting it. The shell no
     * longer touches Mesa: it tells winq what the product wants, and winq asks
     * for it.
     *
     * Mesa's variable remains a global override for A/B runs, and precisely
     * because it is an override we must NOT set it here: if we did,
     * guest/scripts/ab-no-flush-wait.sh would lose its control arm -- both
     * arms would run without waiting. */
    if (GetEnvironmentVariableA("MESA_WGL_NO_FLUSH_WAIT", NULL, 0) != 0) {
        registro_riga(REG_GUSCIO, "MESA_WGL_NO_FLUSH_WAIT is in the environment: "
                      "it is a GLOBAL override inside Mesa and wins over what winq "
                      "asks per context (config gl_flush_wait=%s)",
                      vm_c->gl_attesa_flush ? "yes" : "no");
    }

    /* WINQ_HZ for the child, same path and reason as WINQ_GL above (our
     * environment, not a hand-built block). Battery choice is resolved once per
     * boot; 0 means "automatic" (winq reads the panel itself via
     * GetDeviceCaps(VREFRESH)) and clears any previous override, including on
     * restart in the same instance. It goes via environment instead of command
     * line because winq re-reads it on every scanout change and rotation (see
     * winq_hz_da_annunciare in winq-loop.c): a fixed command line would apply
     * only at boot. */
    {
        SYSTEM_POWER_STATUS alimentazione;
        bool batteria = GetSystemPowerStatus(&alimentazione) &&
                        alimentazione.ACLineStatus == 0 &&
                        alimentazione.BatteryFlag != 255 &&
                        !(alimentazione.BatteryFlag & 128);
        int hz = config_hz_effettivi(vm_c, batteria);
        char hz_buf[16];

        if (hz != 0) {
            snprintf(hz_buf, sizeof(hz_buf), "%d", hz);
            SetEnvironmentVariableA("WINQ_HZ", hz_buf);
        } else {
            /* A restart in the same instance must not inherit the 60 Hz chosen
             * on battery if config now asks for automatic. */
            SetEnvironmentVariableA("WINQ_HZ", NULL);
        }
        registro_riga(REG_GUSCIO, "display refresh at startup: %d Hz "
                      "(0=automatic, battery profile=%s, battery_hz=%d)",
                      hz, batteria ? "yes" : "no", vm_c->hz_batteria);
    }

    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdError = scrivi;
    si.hStdOutput = scrivi;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    /* CREATE_SUSPENDED: attach to the job BEFORE QEMU runs a single
     * instruction. CREATE_NO_WINDOW avoids the separate console of QEMU's
     * console subsystem; the WinQ graphics window is still managed by QEMU as
     * usual. See vm_aggancia_al_job for why we suspend. */
    if (!CreateProcessA(NULL, riga, NULL, NULL, TRUE,
                        CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL,
                        NULL, &si, &pi)) {
        registro_riga(REG_GUSCIO, "cannot start QEMU (%lu)",
                      GetLastError());
        CloseHandle(vm_stderr_lettura);
        CloseHandle(scrivi);
        vm_stderr_lettura = NULL;
        return false;
    }
    CloseHandle(scrivi);
    vm_aggancia_al_job(pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    vm_processo = pi.hProcess;
    sessione_qemu(pi.dwProcessId);
    vm_thread_stderr = CreateThread(NULL, 0, vm_thread_stderr_corpo,
                                    vm_stderr_lettura, 0, NULL);
    registro_riga(REG_GUSCIO, "QEMU started, pid %lu, attempt %d of %d",
                  pi.dwProcessId, vm_tentativo, vm_c->riprove);
    return true;
}

static void vm_uccidi(void)
{
    comandi_annulla();
    if (adb_pronto_chiudi(vm_adb_pronto)) {
        vm_adb_pronto = NULL;
    }
    if (adb_spegni_chiudi(vm_adb_spegni)) {
        vm_adb_spegni = NULL;
    }
    if (vm_processo) {
        DWORD esito;

        TerminateProcess(vm_processo, 1);
        esito = WaitForSingleObject(vm_processo, 5000);
        if (esito == WAIT_TIMEOUT) {
            /* A rare silent failure is worse than a rare announced one: if the
             * process does not die in 5 s we still close the handle and clear
             * the pointer below, and the retry path deletes the serial log and
             * launches a new instance while the old one may still be alive.
             * Readers of the log need to know that. */
            registro_riga(REG_GUSCIO, "QEMU did not end within 5 s of "
                          "TerminateProcess: the process may still "
                          "be alive");
        }
        CloseHandle(vm_processo);
        vm_processo = NULL;
        sessione_qemu(0);
    }
    if (vm_thread_stderr) {
        WaitForSingleObject(vm_thread_stderr, 2000);
        CloseHandle(vm_thread_stderr);
        vm_thread_stderr = NULL;
    }
    if (vm_stderr_lettura) {
        CloseHandle(vm_stderr_lettura);
        vm_stderr_lettura = NULL;
    }
}

bool vm_viva(void)
{
    return vm_processo &&
           WaitForSingleObject(vm_processo, 0) == WAIT_TIMEOUT;
}

void vm_apri(const Config *c)
{
    vm_c = c;
    vm_tentativo = 0;
    vm_usciti_subito = 0;
    vm_vai(VM_PREPARA);
}

VmStato vm_stato(void)
{
    return vm_s;
}

static void vm_tenta_client_spegnimento(void)
{
    if (vm_adb_spegni_avviato) { return; }
    if (!comandi_annulla()) { return; }
    if (!adb_pronto_chiudi(vm_adb_pronto)) { return; }
    vm_adb_pronto = NULL;
    vm_adb_spegni_avviato = true;
    vm_adb_spegni = adb_spegni_avvia(vm_c);
    if (!vm_adb_spegni) {
        registro_riga(REG_GUSCIO, "adb shutdown client could not start: waiting "
                                  "for Android until the shutdown deadline");
    }
}

void vm_avvia_spegnimento(void)
{
    /* The guard also covers VM_MORTA and VM_FALLITA, not just SPEGNIMENTO and
     * USCITO: if a close button called this from VM_MORTA (QEMU already
     * exited on its own), without this check we would still enter
     * VM_SPEGNIMENTO and on the next tick -- with process already NULL --
     * vm_passo would falsely claim "Android shut down and QEMU exited on its
     * own", erasing the MORTA vs. USCITO distinction the design protects on
     * purpose: that distinction decides whether the window stays open (MORTA,
     * with the reason in the log) or closes (USCITO, because we asked). */
    if (vm_s == VM_SPEGNIMENTO || vm_s == VM_USCITO
        || vm_s == VM_MORTA || vm_s == VM_FALLITA) {
        return;
    }
    vm_ora_spegni = vm_adesso();
    vm_vai(VM_SPEGNIMENTO);
    /* The VM timer polls the owned client; a stalled ADB cannot block the UI.
     * Keep the existing shutdown deadline and duplicate-close guard. */
    vm_adb_spegni_avviato = false;
    vm_tenta_client_spegnimento();
}

/* Decides WHAT to do when the user closes the Android window, based on current
 * VM state.
 *
 * INTENTIONALLY EXTRACTED into a pure function: previously this was a
 * two-branch inline "if" in main.c's WM_APP+1 handler (vm_stato() == VM_PRONTO
 * || vm_stato() == VM_ATTESA_ANDROID -> shut down, else -> kill and destroy
 * immediately), across NINE possible states. No test could reach it there. It
 * is the decision behind the CRITICAL BLOCKER "closing twice cuts power to the
 * guest": VM_SPEGNIMENTO fell into the "else" branch, so a second click (or
 * double Alt+F4, or Windows shutdown) during the seconds adb_spegni() is
 * already running killed QEMU IMMEDIATELY, mid reboot -p, on cache=writeback
 * data.img: the data partition can corrupt, and nothing shows in the log
 * because main.c exited before writing a line. The reentry guard in
 * vm_avvia_spegnimento (above) exists and is right, yet was NEVER reached: the
 * caller decided before it. */
AzioneChiusura vm_azione_chiusura(VmStato s)
{
    switch (s) {
    case VM_ATTESA_ANDROID:
        /* Kernel booted, and adb may already answer even before
         * sys.boot_completed is set: still attempt clean shutdown, as before
         * for this state (see main.c prior to extraction). If adb does not
         * answer, adb_spegni fails and logs it; we stay in VM_SPEGNIMENTO and
         * its deadline forces exit. */
    case VM_PRONTO:
        return CHIUSURA_SPEGNI;

    case VM_SPEGNIMENTO:
        /* A shutdown is ALREADY in progress: the exact Critical Blocker case.
         * Calling vm_avvia_spegnimento again would be harmless (its reentry
         * guard blocks it), but main.c's old "else" branch did not call
         * vm_avvia_spegnimento: it called vm_chiudi() + DestroyWindow(),
         * killing IMMEDIATELY. Here we intentionally IGNORE it:
         * VM_SPEGNIMENTO_MS in vm_passo forces exit anyway, so ignoring is
         * safe and never hangs the shell. */
        return CHIUSURA_ATTENDI;

    case VM_AVVIA:
    case VM_ATTESA_KERNEL:
        /* Hard exit, UNAVOIDABLE rather than just convenient: in these two
         * states adbd does not exist in the guest yet (VM_ATTESA_KERNEL lasts
         * VM_ATTESA_KERNEL_MS = 16000 ms from launch, and guest adbd starts
         * much later), so nobody can answer "reboot -p". The caller MUST say
         * so (see main.c), not stay silent: otherwise the user believes a
         * clean shutdown happened when none could. */
        return CHIUSURA_DURA;

    case VM_PREPARA:
    case VM_USCITO:
    case VM_MORTA:
    case VM_FALLITA:
    default:
        /* None of these four states has a QEMU process to shut down cleanly:
         * VM_PREPARA has not created one yet (only verifying files), VM_USCITO
         * already exited because we asked, VM_MORTA exited on its own, and
         * VM_FALLITA never launched successfully (or gave up after
         * vm_c->riprove attempts). "Killing" here is a safe no-op (vm_uccidi
         * checks vm_processo first) and closing is the right action: nothing
         * left to wait for or shut down. */
        return CHIUSURA_DURA;
    }
}

VmStato vm_passo(void)
{
    comandi_pulizia();
    switch (vm_s) {
    case VM_PREPARA: {
        char mancante[MAX_PATH];

        if (!vm_verifica_file(vm_c, mancante, sizeof(mancante))) {
            /* TWO FAMILIES OF MISSING FILES, TWO DIFFERENT MESSAGES, because a
             * single message ("rebuild with the dev scripts") was TRUE for
             * only half the cases and FALSE -- a dead end -- for the other.
             *
             * vendor.img (vm_necessari_fissi[2]) and the active variant's
             * system.img do NOT ship in the release package: they download
             * themselves on first run (vendor_prepara and
             * variante_prepara_attiva in main.c, called BEFORE vm_apri, i.e.,
             * before we can ever reach VM_PREPARA here). If either is still
             * missing -- that attempt failed, or the file was removed by hand
             * after a good start -- the real cause is almost always the
             * network, NEVER a missing dev environment: telling someone who
             * just unzipped a release to "rebuild with build-guest-kernel.sh"
             * would be as false a diagnosis as the "hung" kernel this whole
             * fix exists to avoid.
             *
             * Kernel, initramfs.img, and habumi-qemu.exe DO ship in the
             * package (or are the executable itself): if missing, the package
             * is incomplete or it is a dev environment, and the build-script
             * message stays right -- sensible ONLY for developers, a declared
             * limitation, not fixed here. */
            const char *immagine_attiva;

            var_percorsi(vm_c->variante, &immagine_attiva, NULL);
            if (!strcmp(mancante, vm_necessari_fissi[2]) ||
                !strcmp(mancante, immagine_attiva)) {
                registro_riga(REG_GUSCIO, "%s is missing: it is an image that "
                              "downloads itself on first run, so an "
                              "Internet connection is needed. Check the "
                              "connection and start Habumi again.",
                              mancante);
            } else {
                registro_riga(REG_GUSCIO, "%s is missing. If it is the kernel or "
                              "the initramfs, rebuild them with "
                              "guest/scripts/build-guest-kernel.sh e "
                              "guest/scripts/build-all.ps1; if it is adb.exe, "
                              "copy it next to this executable.",
                              mancante);
            }
            vm_vai(VM_FALLITA);
            break;
        }
        vm_vai(VM_AVVIA);
        break;
    }

    case VM_AVVIA:
        vm_tentativo++;
        if (vm_tentativo > vm_c->riprove) {
            /* TWO DIFFERENT BUGS, and previously we always reported the second.
             *
             * If QEMU exited immediately every time, the kernel NEVER started:
             * the reason is in the [qemu] lines and retrying accomplishes
             * nothing, since there is no race to replay. Saying "the kernel
             * hung" sends people hunting a non-deterministic bug where
             * something is simply broken and deterministic -- really happened:
             * a missing guest/logs folder in the release package made QEMU's
             * -serial fail, and the verdict blamed the kernel.
             *
             * The WHPX race is real, but it is the OTHER case: QEMU stays
             * alive and serial never arrives. */
            if (vm_usciti_subito >= vm_tentativo - 1) {
                registro_riga(REG_GUSCIO, "%d attempts failed: QEMU exited "
                              "immediately EVERY time, so the kernel never "
                              "started. The reason is in the [qemu] lines "
                              "above -- this is not the non-deterministic "
                              "start-up fault, and retrying does not help.",
                              vm_c->riprove);
                vm_vai(VM_FALLITA);
                break;
            }
            registro_riga(REG_GUSCIO, "%d attempts failed, down to %d vCPU. "
                          "If every attempt produced ZERO serial lines the "
                          "guest produced no observable serial progress; if it "
                          "produced "
                          "some and then stopped, look at the [guest] lines "
                          "for where it stopped.", vm_c->riprove, vm_vcpu_ora);
            vm_vai(VM_FALLITA);
            break;
        }
        /* Compare only two silence timeouts on the same CPU count, never a
         * QEMU exit or a boot still making progress. */
        if (vm_tentativo == 1) {
            vm_vcpu_ora = vm_c->vcpu;
            vm_punto_blocco_prec[0] = 0;
            vm_cpu_blocco_prec = 0;
        } else {
            int prima = vm_vcpu_ora;
            int prossima = vm_riprova_vcpu(prima, vm_righe_totali,
                vm_blocco_silenzio, vm_punto_seriale, vm_punto_blocco_prec,
                vm_cpu_blocco_prec);
            if (prossima != prima) {
                registro_riga(REG_GUSCIO, "boot silence timeout: %s. "
                    "Retrying with %d vCPU instead of %d; this is a "
                    "compatibility fallback, not a diagnosis.",
                    vm_righe_totali == 0 ? "no serial output" :
                    "two attempts ended at the same normalized message",
                    prossima, prima);
            }
            if (vm_blocco_silenzio) {
                memcpy(vm_punto_blocco_prec, vm_punto_seriale,
                       sizeof(vm_punto_blocco_prec));
                vm_cpu_blocco_prec = prima;
            } else {
                vm_punto_blocco_prec[0] = 0;
                vm_cpu_blocco_prec = 0;
            }
            vm_vcpu_ora = prossima;
        }
        if (!vm_lancia()) {
            vm_vai(VM_FALLITA);
            break;
        }
        vm_vai(VM_ATTESA_KERNEL);
        break;

    case VM_ATTESA_KERNEL: {
        int nuove = vm_segui_seriale();
        DWORD da_avvio, da_riga;

        vm_righe_totali += nuove;
        if (nuove > 0) {
            vm_ora_ultima_riga = vm_adesso();
        }
        if (!vm_viva()) {
            registro_riga(REG_GUSCIO, "QEMU exited immediately: the reason is "
                                      "in the [qemu] lines above");
            vm_usciti_subito++;
            vm_uccidi();
            vm_vai(VM_AVVIA);
            break;
        }

        /* Two hundred lines suffice AS SOON AS THEY ARRIVE, not at a deadline:
         * on a fast machine that happens before sixteen seconds, with no
         * reason to make it wait. */
        if (vm_righe_totali < VM_RIGHE_SANE) {
            da_avvio = vm_adesso() - vm_ora_stato;
            da_riga  = vm_adesso() - vm_ora_ultima_riga;

            /* Do not judge before the grace minimum: a kernel's first lines
             * can lag a few seconds even when everything is fine. */
            if (da_avvio < VM_ATTESA_KERNEL_MS) {
                break;
            }
            /* Lines are still arriving: slow, not hung. Wait up to the cap. */
            if (da_riga < VM_KERNEL_SILENZIO_MS && da_avvio < VM_KERNEL_TETTO_MS) {
                break;
            }
            /* The message says WHICH of the two happened, because they point
             * to different places: silent serial is a stalled guest, hitting
             * the cap is a live guest too slow for us. */
            vm_blocco_silenzio = da_riga >= VM_KERNEL_SILENZIO_MS;
            if (vm_blocco_silenzio) {
                registro_riga(REG_GUSCIO, "boot silence timeout: %d serial lines, then "
                              "nothing for %lu s -- reached the %lu s "
                              "silence limit (needs %d lines): "
                              "closing and retrying",
                              vm_righe_totali, (unsigned long)(da_riga / 1000),
                              (unsigned long)(VM_KERNEL_SILENZIO_MS / 1000),
                              VM_RIGHE_SANE);
            } else {
                registro_riga(REG_GUSCIO, "boot still going after %lu s but "
                              "only %d of %d lines -- too slow to wait for: "
                              "closing and retrying",
                              (unsigned long)(da_avvio / 1000),
                              vm_righe_totali, VM_RIGHE_SANE);
            }
            vm_uccidi();
            vm_vai(VM_AVVIA);
            break;
        }
        registro_riga(REG_GUSCIO, "the kernel started (%d serial lines)",
                      vm_righe_totali);
        /* If fallback got it booting the user must know, or next run will pay
         * the failed attempts all over again. */
        if (vm_vcpu_ora != vm_c->vcpu) {
            registro_riga(REG_GUSCIO, "it started with %d vCPU, not the %d in "
                          "config.txt. Put vcpu=%d in runtime/bin/config.txt to "
                          "skip the failed attempts next time.",
                          vm_vcpu_ora, vm_c->vcpu, vm_vcpu_ora);
        }
        /* Reset on every entry: after a retry, the previous attempt's counters
         * would say "no new lines" on a guest that just resumed speaking. */
        vm_righe_dette_android = -1;
        vm_dichiarazioni_android = 0;
        vm_vai(VM_ATTESA_ANDROID);
        break;
    }

    case VM_ATTESA_ANDROID:
        vm_righe_totali += vm_segui_seriale();
        if (!vm_viva()) {
            registro_riga(REG_GUSCIO, "QEMU exited while Android was booting");
            vm_uccidi();
            vm_vai(VM_FALLITA);
            break;
        }
        /* Only one owned asynchronous check. The UI timer keeps following
         * serial/QEMU while a query or connection is pending. */
        if (vm_adb_pronto) {
            AdbProntoStato stato = adb_pronto_passo(vm_adb_pronto);
            if (stato != ADB_PRONTO_ATTESA && adb_pronto_chiudi(vm_adb_pronto)) {
                vm_adb_pronto = NULL;
                vm_ora_ultima_adb = vm_adesso();
                if (stato == ADB_PRONTO_SI) {
                    registro_riga(REG_GUSCIO, "Android is ready (boot complete; compositor and SystemUI PIDs stable across two checks)");
                    vm_vai(VM_PRONTO);
                    break;
                }
            }
        }
        if (!vm_adb_pronto && vm_adesso() - vm_ora_ultima_adb >= 2000) {
            vm_ora_ultima_adb = vm_adesso();
            vm_adb_pronto = adb_pronto_avvia(vm_c);
        }
        if (vm_adesso() - vm_ora_stato > VM_ATTESA_ANDROID_MS) {
            /* TWO MESSAGES, BECAUSE THERE ARE TWO SITUATIONS.
             *
             * The old single message sent people looking for "where boot
             * stopped" even when boot had not stopped at all: printed 51 times
             * in a row on a boot that THEN SUCCEEDED. A message accusing a
             * nonexistent fault is worse than silence: it wastes reading
             * unrelated lines and causes users to kill a session that would
             * have finished.
             *
             * Same criterion as the previous state: if serial lines ADVANCE
             * the guest is alive and slow, if frozen it is hung. Nothing is
             * closed here either way -- the window stays usable by touch -- so
             * the whole difference is what we tell the reader.
             *
             * On the first report there is no baseline yet, so use the total:
             * if lines arrived during two minutes waiting for Android, the
             * guest is talking. */
            int nuove = vm_righe_nuove(vm_righe_totali,
                                       vm_righe_dette_android);

            vm_dichiarazioni_android++;
            vm_righe_dette_android = vm_righe_totali;
            if (nuove > 0) {
                /* Two lines: registro_riga silently truncates at 256 bytes. */
                registro_riga(REG_GUSCIO, "no sys.boot_completed after %d "
                              "minutes, but the guest is ALIVE and slow: %d new "
                              "serial lines since the last check, %d in all.",
                              vm_dichiarazioni_android * 2, nuove,
                              vm_righe_totali);
                registro_riga(REG_GUSCIO, "nothing is stuck. The window is "
                              "already usable with touch and keyboard; the "
                              "buttons turn on when adb answers.");
            } else {
                /* Do NOT enter VM_PRONTO: that enables the buttons, and
                 * buttons go through adb. If adb does not answer, active
                 * buttons doing nothing would be worse than grey ones -- the
                 * user would think Android is broken instead of the channel.
                 * Stay waiting and log it, so the VM stays usable with mouse
                 * and touch while the log says what is missing. */
                registro_riga(REG_GUSCIO, "no sys.boot_completed after %d "
                              "minutes, and the serial has gone quiet too: %d "
                              "lines, none new since the last check. Look at "
                              "the [guest] lines to see where the boot "
                              "stopped.",
                              vm_dichiarazioni_android * 2, vm_righe_totali);
                registro_riga(REG_GUSCIO, "the window stays usable with touch "
                              "and keyboard, but the buttons stay grey, and "
                              "closing will be HARD: without adb there is no "
                              "clean shutdown.");
            }
            vm_ora_stato = vm_adesso();   /* report again every two minutes */
        }
        break;

    case VM_PRONTO:
        vm_righe_totali += vm_segui_seriale();
        if (!vm_viva()) {
            /* VM_MORTA, not VM_USCITO, and the difference matters: here QEMU
             * exited without us asking. Closing the shell would take the log
             * with it -- the only place showing why. Stay open until the user
             * closes. */
            registro_riga(REG_GUSCIO, "QEMU exited on its own. The window stays "
                          "open: the reason is in the lines above.");
            vm_uccidi();
            vm_vai(VM_MORTA);
        }
        break;

    case VM_SPEGNIMENTO:
        vm_tenta_client_spegnimento();
        if (vm_adb_spegni && adb_spegni_passo(vm_adb_spegni) != ADB_SPEGNI_ATTESA &&
            adb_spegni_chiudi(vm_adb_spegni)) {
            vm_adb_spegni = NULL;
        }
        vm_righe_totali += vm_segui_seriale();
        if (!vm_viva()) {
            registro_riga(REG_GUSCIO, "Android shut down and QEMU exited on "
                          "its own in %lu ms", vm_adesso() - vm_ora_spegni);
            vm_uccidi();
            vm_vai(VM_USCITO);
            break;
        }
        if (vm_adesso() - vm_ora_spegni > VM_SPEGNIMENTO_MS) {
            registro_riga(REG_GUSCIO, "shutdown went past %d s: FORCING. "
                          "The data partition may not have been closed "
                          "cleanly.", VM_SPEGNIMENTO_MS / 1000);
            vm_uccidi();
            vm_vai(VM_USCITO);
        }
        break;

    case VM_USCITO:
    case VM_MORTA:
    case VM_FALLITA:
        break;
    }
    return vm_s;
}

void vm_chiudi(void)
{
    vm_uccidi();
    if (vm_seriale) {
        fclose(vm_seriale);
        vm_seriale = NULL;
    }
}
