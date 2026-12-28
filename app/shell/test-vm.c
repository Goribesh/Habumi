/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* test-vm.c -- tests for argument assembly, without launching QEMU.
 *
 * Why it is worth testing: the script this shell replaces had a bug right
 * here. Passing arguments as an ARRAY, Start-Process joined them with spaces
 * without quoting those containing spaces, so QEMU received
 * "printk.devkmsg=on" as a filename. Quoting by hand, the quotes ended up
 * inside the value and the kernel read
 *     Kernel command line: "console=ttyAMA0 audit=0"
 * i.e. it did not configure the serial console and ignored all androidboot.*:
 * the guest appeared to hang and the window stayed on "Display output is not
 * active". A test checking the string costs one second and closes that class
 * of bug. */
#include <stdio.h>
#include <string.h>
#include "vm.c"

static int totali = 0;
static int fallimenti = 0;

#define CHECK(expr) do { \
    totali++; \
    if (!(expr)) { \
        fallimenti++; \
        printf("FALLITO %s:%d  %s\n", __FILE__, __LINE__, #expr); \
    } \
} while (0)

static void ci_sono_i_pezzi_indispensabili(void)
{
    Config c;
    char buf[4096];

    config_default(&c);
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "-M virt") != NULL);
    CHECK(strstr(buf, "-accel whpx") != NULL);
    CHECK(strstr(buf, "-cpu host") != NULL);
    CHECK(strstr(buf, "-m 6144") != NULL);
    CHECK(strstr(buf, "-smp 6") != NULL);
    CHECK(strstr(buf, "virtio-gpu-gl-pci") != NULL);
    CHECK(strstr(buf, "venus=on") != NULL);
    CHECK(strstr(buf, "blob=on") != NULL);
    CHECK(strstr(buf, "-display winq,gl=on") != NULL);
    CHECK(strstr(buf, "virtio-keyboard-pci") != NULL);
    CHECK(strstr(buf, "virtio-multitouch-pci") != NULL);
}

/* The wheel needs a mouse, and a mouse wired in a specific way. These tests
 * guard a mechanism that, if broken, fails silently on one side (no scrolling)
 * and loudly on the other (no touch). */
static void il_mouse_c_e_e_non_e_legato_alla_console(void)
{
    Config c;
    char buf[4096];

    config_default(&c);
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) > 0);
    /* The mouse is required because it is the only device declaring REL_WHEEL. */
    CHECK(strstr(buf, "-device virtio-mouse-pci ") != NULL);
    /* Binding the other two to the console is what keeps the mouse from
     * stealing touch: without it, the first handler claiming BTN also grabs
     * INPUT_BUTTON_TOUCH. */
    CHECK(strstr(buf, "id=gpu0") != NULL);
    CHECK(strstr(buf, "virtio-keyboard-pci,display=gpu0") != NULL);
    CHECK(strstr(buf, "virtio-multitouch-pci,display=gpu0") != NULL);
    /* The mouse must NOT have display=: if someone added it "for consistency",
     * the wheel would route back to multitouch and stop scrolling, with no
     * error anywhere. This test exists to block that change, which is why it
     * is written as a negative assertion. */
    CHECK(strstr(buf, "virtio-mouse-pci,display") == NULL);
}

static void la_riga_del_kernel_e_citata_una_volta_sola(void)
{
    Config c;
    char buf[4096];
    const char *p;
    int virgolette = 0;

    config_default(&c);
    vm_argomenti(&c, buf, sizeof(buf));
    p = strstr(buf, "-append");
    CHECK(p != NULL);
    if (!p) {
        return;
    }
    /* There must be "console=ttyAMA0 ..." in quotes, and quotes must not
     * appear INSIDE the value. */
    CHECK(strstr(p, "\"console=ttyAMA0") != NULL);
    CHECK(strstr(p, "\\\"") == NULL);
    for (; *p && *p != '\n'; p++) {
        if (*p == '"') {
            virgolette++;
        }
    }
    CHECK(virgolette == 2);
}

static void la_porta_adb_finisce_nell_inoltro(void)
{
    Config c;
    char buf[4096];

    config_default(&c);
    c.porta_adb = 16000;
    vm_argomenti(&c, buf, sizeof(buf));
    CHECK(strstr(buf, "hostfwd=tcp:127.0.0.1:16000-:5555") != NULL);
}

static void la_risoluzione_diventa_xres_e_yres(void)
{
    Config c;
    char buf[4096];

    config_default(&c);
    c.larghezza = 800;
    c.altezza = 1280;
    vm_argomenti(&c, buf, sizeof(buf));
    CHECK(strstr(buf, "xres=800") != NULL);
    CHECK(strstr(buf, "yres=1280") != NULL);
}

static void l_audio_compare_solo_se_acceso(void)
{
    Config c;
    char buf[4096];

    /* Default is ON, so both pieces are present without anyone touching
     * config. */
    config_default(&c);
    vm_argomenti(&c, buf, sizeof(buf));
    /* out.fixed-settings=off is MEASURED, not cosmetic: without it, QEMU opens
     * output at 44100 and resamples the guest's 48000 every frame. With the
     * test tone, zero samples -- i.e. dropouts heard as choppy audio -- drop
     * from 37% to 14%, and the average peak rises from 0.0249 to 0.0360. */
    CHECK(strstr(buf, "-audiodev dsound,id=a0,out.fixed-settings=off") != NULL);
    /* The host buffer stays below the 4096-frame (85.3 ms) guest HAL ring so
     * it cannot starve the guest, while absorbing 14-22 ms host/GPU gaps that
     * wrapped the older 30 ms buffer (A/B on 28/12/2026: 100-101% played over
     * 17/17 s at 80000 us vs 89-97% at 30000 us). */
    CHECK(strstr(buf, "out.buffer-length=80000") != NULL);
    CHECK(strstr(buf, "timer-period=2500") != NULL);
    CHECK(strstr(buf, "virtio-sound-pci,audiodev=a0") != NULL);

    /* And turning it off must remove BOTH: an audiodev without the device, or
     * the device without the audiodev, is a command line QEMU rejects. */
    c.audio = false;
    vm_argomenti(&c, buf, sizeof(buf));
    CHECK(strstr(buf, "audiodev") == NULL);
    CHECK(strstr(buf, "virtio-sound-pci") == NULL);
}

static void un_buffer_troppo_piccolo_ritorna_zero(void)
{
    Config c;
    char buf[32];

    config_default(&c);
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) == 0);
}

/* This bug was found by RUNNING the shell, not reading vm.c: the shell stopped
 * with "manca guest/images/initramfs.img" while the file actually lives under
 * guest/images/android/. None of the tests above caught it, because they check
 * pieces of the string (flags, numbers, quotes) rather than full paths. The
 * kernel stays in guest/images/ because it comes from a different build chain
 * (build-guest-kernel.sh) than the guest images (build-all.ps1, which writes
 * them under android/): the test below blocks flattening both folders into one. */
static void i_percorsi_delle_immagini_sono_sotto_android(void)
{
    Config c;
    char buf[4096];

    config_default(&c);
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "-kernel guest/images/kernel-guest-arm64") != NULL);
    CHECK(strstr(buf, "guest/images/android/initramfs.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/system.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/vendor.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/data.img") != NULL);
    /* The flattened form is the bug: if it comes back, this must fail. */
    CHECK(strstr(buf, "guest/images/system.img") == NULL);
}

/* The variant picks which pair of images lands on the command line: see
 * var_percorsi in variants.h. vendor.img stays fixed for both variants -- all
 * project customizations travel in initramfs, not in the two system images. */
static void la_variante_sceglie_le_immagini(void)
{
    Config c;
    char buf[4096];

    config_default(&c);
    c.variante = VAR_VANILLA;
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "guest/images/android/system.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/data.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/vendor.img") != NULL);
    CHECK(strstr(buf, "system-gapps.img") == NULL);
    CHECK(strstr(buf, "data-gapps.img") == NULL);

    config_default(&c);
    c.variante = VAR_GAPPS;
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "guest/images/android/system-gapps.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/data-gapps.img") != NULL);
    CHECK(strstr(buf, "guest/images/android/vendor.img") != NULL);
    CHECK(strstr(buf, "system.img") == NULL);
    CHECK(strstr(buf, "data.img") == NULL);
}

/* Review Important 1: no test tied the vm_necessari list (what vm_verifica_file
 * checks) to the string produced by vm_argomenti (what QEMU actually
 * receives). If the two lists drift apart again -- exactly the bug just fixed,
 * with images moved under android/ -- this test must fail on its own without
 * depending on which files exist on the machine: it checks the INVARIANT that
 * every path in vm_necessari starting with "guest/" appears inside the string
 * vm_argomenti writes.
 *
 * Paths not starting with "guest/" are skipped on purpose:
 * runtime/bin/habumi-qemu.exe is the executable itself, never an argument
 * passed to itself, and adb.exe has nothing to do with QEMU's command line
 * (opened by a separate process). Not an oversight: those are the only two
 * entries in vm_necessari with no business in buf. */
static void invariante_necessari_in_argomenti(VarNome variante)
{
    Config c;
    char buf[4096];
    int i;
    const char *percorso;

    config_default(&c);
    c.variante = variante;
    CHECK(vm_argomenti(&c, buf, sizeof(buf)) > 0);

    for (i = 0; (percorso = vm_file_necessario(c.variante, i)) != NULL; i++) {
        if (strncmp(percorso, "guest/", 7) != 0) {
            continue;
        }
        CHECK(strstr(buf, percorso) != NULL);
    }
}

/* FINAL review Important 1 (after introducing variants): the test above ALWAYS
 * called config_default(), i.e. always vanilla, so it could not catch
 * vm_necessari staying hardcoded to vanilla while vm_argomenti picked the
 * right images for the active variant -- the exact bug this review found. A
 * test that does not distinguish the two cases proves nothing: therefore
 * exercise the invariant on BOTH variants, not just the default. */
static void ogni_percorso_guest_di_vm_necessari_e_negli_argomenti(void)
{
    invariante_necessari_in_argomenti(VAR_VANILLA);
    invariante_necessari_in_argomenti(VAR_GAPPS);
}

/* Final review Important 1, second check: the test above only checks that the
 * FIXED files (kernel, initramfs, vendor.img) are in the arguments for both
 * variants -- yet those three never change, so alone they do not catch the bug
 * of the two swapped images. This test checks the exact TWO images that depend
 * on the variant: with gapps active, the required-file list must contain
 * system-gapps.img and data-gapps.img, and must NOT contain system.img or
 * data.img -- if vm_file_necessario ever ignored the variant again and always
 * returned the vanilla pair, this test catches it even without inspecting
 * vm_argomenti. */
static void con_gapps_i_necessari_sono_le_immagini_gapps(void)
{
    int i;
    const char *percorso;
    bool ha_system_gapps = false;
    bool ha_data_gapps = false;
    bool ha_system_vanilla = false;
    bool ha_data_vanilla = false;

    for (i = 0; (percorso = vm_file_necessario(VAR_GAPPS, i)) != NULL; i++) {
        if (!strcmp(percorso, "guest/images/android/system-gapps.img")) {
            ha_system_gapps = true;
        }
        if (!strcmp(percorso, "guest/images/android/data-gapps.img")) {
            ha_data_gapps = true;
        }
        if (!strcmp(percorso, "guest/images/android/system.img")) {
            ha_system_vanilla = true;
        }
        if (!strcmp(percorso, "guest/images/android/data.img")) {
            ha_data_vanilla = true;
        }
    }
    CHECK(ha_system_gapps);
    CHECK(ha_data_gapps);
    CHECK(!ha_system_vanilla);
    CHECK(!ha_data_vanilla);
}

/* Review Important 1, second check: this calls vm_verifica_file for real on
 * this machine's filesystem. If all files exist it must return true. If one
 * is missing, what matters is that "mancante" is non-empty: it is the name
 * the shell shows the user, and an empty string would be as useless an error
 * message as no message at all. */
static void vm_verifica_file_riporta_un_nome_utile_se_manca_qualcosa(void)
{
    Config c;
    char mancante[512];
    bool trovato;

    config_default(&c);
    mancante[0] = '\0';
    trovato = vm_verifica_file(&c, mancante, sizeof(mancante));
    if (trovato) {
        CHECK(trovato);
    } else {
        CHECK(mancante[0] != '\0');
    }
}

/* Final review Critical Blocker: "closing twice pulls the plug on the guest".
 * The decision used to be a two-branch inline "if" in the WM_APP+1 handler in
 * main.c, across nine possible states, and no test could reach it. Extracted
 * into vm_azione_chiusura (vm.c), it is tested here state by state: one CHECK
 * for each of the nine VmStato values, keeping the whole mapping protected,
 * not just the case that caused the bug (VM_SPEGNIMENTO). See vm.c for the
 * rationale of each row. */
static void ogni_stato_ha_la_sua_azione_di_chiusura(void)
{
    CHECK(vm_azione_chiusura(VM_PREPARA) == CHIUSURA_DURA);
    CHECK(vm_azione_chiusura(VM_AVVIA) == CHIUSURA_DURA);
    CHECK(vm_azione_chiusura(VM_ATTESA_KERNEL) == CHIUSURA_DURA);
    CHECK(vm_azione_chiusura(VM_ATTESA_ANDROID) == CHIUSURA_SPEGNI);
    CHECK(vm_azione_chiusura(VM_PRONTO) == CHIUSURA_SPEGNI);
    /* THIS IS THE CASE THAT CAUSED THE BLOCKER: before the fix, the caller
     * treated VM_SPEGNIMENTO as "else", i.e. immediate kill instead of wait. */
    CHECK(vm_azione_chiusura(VM_SPEGNIMENTO) == CHIUSURA_ATTENDI);
    CHECK(vm_azione_chiusura(VM_USCITO) == CHIUSURA_DURA);
    CHECK(vm_azione_chiusura(VM_MORTA) == CHIUSURA_DURA);
    CHECK(vm_azione_chiusura(VM_FALLITA) == CHIUSURA_DURA);
}

/* Decision between the two two-minute messages. Worth testing for the same
 * reason as kernel command-line quoting: the failure it closes had already
 * happened, and it was not a math bug but a message accusing a stalled boot
 * while the guest was talking -- printed 51 times during a session that later
 * finished booting. */
static void il_guardiano_distingue_vivo_e_lento_da_fermo(void)
{
    /* First report: use the total, because there is no previous count. */
    CHECK(vm_righe_nuove(0, -1) == 0);
    CHECK(vm_righe_nuove(1, -1) == 1);
    CHECK(vm_righe_nuove(2144, -1) == 2144);

    /* Subsequent reports: the delta matters, not the total. That is the core
     * of the bug: 2144 lines stuck for two minutes is a stalled guest, not a
     * guest that spoke 2144 times. */
    CHECK(vm_righe_nuove(2144, 2144) == 0);
    CHECK(vm_righe_nuove(2145, 2144) == 1);
    CHECK(vm_righe_nuove(2400, 2144) == 256);

    /* A total that goes backward must not produce a negative number, which
     * would look "stalled" right where the guest restarted. */
    CHECK(vm_righe_nuove(0, 2144) == 0);
    CHECK(vm_righe_nuove(10, 2144) == 0);
}

static void il_punto_di_blocco_non_e_il_numero_di_righe(void)
{
    char a[512], b[512], piccolo[8];
    vm_punto_normalizza("[ 35.210] calling chr_dev_init+0x0/0xa8 @ 1\r", a, sizeof(a));
    vm_punto_normalizza("[ 98.789] calling chr_dev_init+0x4/0xb0 @ 42", b, sizeof(b));
    CHECK(!strcmp(a, "calling chr_dev_init"));
    CHECK(!strcmp(a, b));
    /* 164 and 168 lines both reach the same initcall: the total does not decide. */
    CHECK(vm_riprova_vcpu(6, 164, true, a, b, 6) == 3);
    CHECK(vm_riprova_vcpu(6, 168, true, a, b, 6) == 3);
    CHECK(vm_riprova_vcpu(3, 168, true, a, b, 6) == 3);
    CHECK(vm_riprova_vcpu(3, 168, true, a, b, 3) == 1);
    CHECK(vm_riprova_vcpu(1, 168, true, a, b, 1) == 1);
    vm_punto_normalizza("[ 98.789] calling another_init+0x0/0xa8 @ 1", b, sizeof(b));
    CHECK(vm_riprova_vcpu(6, 164, true, a, b, 6) == 6);
    CHECK(vm_riprova_vcpu(6, 164, false, a, a, 6) == 6);
    CHECK(vm_riprova_vcpu(6, 164, true, "", "", 6) == 6);
    CHECK(vm_riprova_vcpu(6, 0, true, "", "", 0) == 3);
    CHECK(vm_riprova_vcpu(6, 0, false, "", "", 0) == 6);
    vm_punto_normalizza("[ 1.23] ordinary message 123", a, sizeof(a));
    CHECK(!strcmp(a, "ordinary message 123"));
    vm_punto_normalizza("[not a timestamp] preserve this", a, sizeof(a));
    CHECK(!strcmp(a, "[not a timestamp] preserve this"));
    vm_punto_normalizza("[ 1.23]   \r\n", a, sizeof(a));
    CHECK(!a[0]);
    vm_punto_normalizza("different suffixes must not match", piccolo, sizeof(piccolo));
    CHECK(!piccolo[0]);
}

static void il_riavvio_chiude_il_proprio_lettore_prima_di_ruotare(void)
{
    char precedente[MAX_PATH];
    char temporanea[MAX_PATH];
    char radice[MAX_PATH];
    char archivio[MAX_PATH];
    char letto[64] = {0};
    WIN32_FIND_DATAA dato;
    HANDLE ricerca;
    FILE *f;
    Config c;

    CHECK(GetCurrentDirectoryA(sizeof(precedente), precedente) > 0);
    CHECK(GetTempPathA(sizeof(temporanea), temporanea) > 0);
    CHECK(GetTempFileNameA(temporanea, "hvm", 0, radice) != 0);
    CHECK(DeleteFileA(radice));
    CHECK(CreateDirectoryA(radice, NULL));
    CHECK(SetCurrentDirectoryA(radice));
    CHECK(CreateDirectoryA("guest", NULL));
    CHECK(CreateDirectoryA("guest/logs", NULL));
    f = fopen("guest/logs/serial.log", "wb");
    CHECK(f != NULL);
    if (f) {
        fputs("prova della sessione precedente\n", f);
        fclose(f);
    }
    vm_seriale = fopen("guest/logs/serial.log", "rb");
    CHECK(vm_seriale != NULL);
    vm_seriale_pos = 0;
    vm_seriale_frammento = false;
    CHECK(vm_segui_seriale() == 1);
    CHECK(!strcmp(vm_punto_seriale, "prova della sessione precedente"));
    f = fopen("guest/logs/serial.log", "ab");
    CHECK(f != NULL);
    if (f) {
        fputs("[ 35.210] calling chr_dev_init", f);
        fclose(f);
    }
    CHECK(vm_segui_seriale() == 0);
    CHECK(!strcmp(vm_punto_seriale, "prova della sessione precedente"));
    f = fopen("guest/logs/serial.log", "ab");
    CHECK(f != NULL);
    if (f) {
        fputs("+0x0/0xa8 @ 1\n", f);
        fclose(f);
    }
    CHECK(vm_segui_seriale() == 1);
    CHECK(!strcmp(vm_punto_seriale, "calling chr_dev_init"));
    f = fopen("guest/logs/serial.log", "ab");
    CHECK(f != NULL);
    if (f) {
        for (int i = 0; i < 1200; i++) { fputc('x', f); }
        fputc('\n', f);
        fclose(f);
    }
    CHECK(vm_segui_seriale() > 1);
    CHECK(!vm_punto_seriale[0]);
    CHECK(!DeleteFileA("guest/logs/serial.log"));
    CHECK(GetLastError() == ERROR_SHARING_VIOLATION);
    config_default(&c);
    vm_c = &c;
    /* Launch fails because runtime/bin/habumi-qemu.exe does not exist here.
     * Rotation must already have succeeded, though, without losing the
     * evidence. */
    CHECK(!vm_lancia());
    CHECK(vm_seriale == NULL);
    CHECK(!vm_punto_seriale[0] && !vm_blocco_silenzio && !vm_seriale_frammento);
    CHECK(GetFileAttributesA("guest/logs/serial.log") ==
          INVALID_FILE_ATTRIBUTES);
    ricerca = FindFirstFileA("guest/logs/archive/serial-*.log", &dato);
    CHECK(ricerca != INVALID_HANDLE_VALUE);
    if (ricerca != INVALID_HANDLE_VALUE) {
        snprintf(archivio, sizeof(archivio), "guest/logs/archive/%s",
                 dato.cFileName);
        f = fopen(archivio, "rb");
        CHECK(f != NULL);
        if (f) {
            CHECK(fgets(letto, sizeof(letto), f) != NULL);
            CHECK(!strcmp(letto, "prova della sessione precedente\n"));
            fclose(f);
        }
        FindClose(ricerca);
        CHECK(DeleteFileA(archivio));
    }
    vm_chiudi();
    DeleteFileA("guest/logs/serial.log");
    CHECK(RemoveDirectoryA("guest/logs/archive"));
    CHECK(RemoveDirectoryA("guest/logs"));
    CHECK(RemoveDirectoryA("guest"));
    CHECK(SetCurrentDirectoryA(precedente));
    CHECK(RemoveDirectoryA(radice));
    vm_c = NULL;
}

/* Runs the real vm_lancia with this executable standing in for QEMU. No guest
 * is started: the child measures console and stderr before exiting. */
static void qemu_non_crea_console_e_conserva_stderr(void)
{
    char previous[MAX_PATH], temporary[MAX_PATH], root[MAX_PATH], self[MAX_PATH];
    char result[128] = {0}, logs[8192];
    Config c;
    FILE *file;
    bool launched, marker = false;
    CHECK(GetCurrentDirectoryA(sizeof(previous), previous) > 0);
    CHECK(GetModuleFileNameA(NULL, self, sizeof(self)) > 0);
    if (!GetTempPathA(sizeof(temporary), temporary) ||
        !GetTempFileNameA(temporary, "hqc", 0, root)) { CHECK(false); return; }
    CHECK(DeleteFileA(root));
    CHECK(CreateDirectoryA(root, NULL));
    if (!SetCurrentDirectoryA(root)) { CHECK(false); return; }
    CHECK(CreateDirectoryA("runtime", NULL));
    CHECK(CreateDirectoryA("runtime/bin", NULL));
    CHECK(CreateDirectoryA("guest", NULL));
    CHECK(CreateDirectoryA("guest/logs", NULL));
    CHECK(CopyFileA(self, "runtime/bin/habumi-qemu.exe", TRUE));
    config_default(&c);
    vm_c = &c;
    CHECK(SetEnvironmentVariableA("HABUMI_VM_CONSOLE_PROBE", "1"));
    launched = vm_lancia();
    SetEnvironmentVariableA("HABUMI_VM_CONSOLE_PROBE", NULL);
    CHECK(launched);
    if (launched) {
        DWORD code = 0;
        CHECK(WaitForSingleObject(vm_processo, 5000) == WAIT_OBJECT_0);
        CHECK(GetExitCodeProcess(vm_processo, &code) && code == 23);
        CHECK(WaitForSingleObject(vm_thread_stderr, 5000) == WAIT_OBJECT_0);
        file = fopen("console-probe.txt", "rb");
        CHECK(file != NULL);
        if (file) {
            fread(result, 1, sizeof(result) - 1, file);
            fclose(file);
            CHECK(strstr(result, "console=0") != NULL);
            CHECK(strstr(result, "pipe=1") != NULL);
        }
        while (registro_nuove(logs, sizeof(logs)) > 0) {
            if (strstr(logs, "qemu-console-free-stderr")) { marker = true; }
        }
        CHECK(marker);
    }
    vm_chiudi();
    vm_c = NULL;
    CHECK(DeleteFileA("runtime/bin/habumi-qemu.exe"));
    CHECK(DeleteFileA("console-probe.txt"));
    CHECK(RemoveDirectoryA("runtime/bin"));
    CHECK(RemoveDirectoryA("runtime"));
    CHECK(RemoveDirectoryA("guest/logs"));
    CHECK(RemoveDirectoryA("guest"));
    CHECK(SetCurrentDirectoryA(previous));
    CHECK(RemoveDirectoryA(root));
}

int main(void)
{
    if (getenv("HABUMI_VM_CONSOLE_PROBE")) {
        FILE *report = fopen("console-probe.txt", "wb");
        if (!report) { return 2; }
        fprintf(report, "console=%d\npipe=%d\n", GetConsoleWindow() != NULL,
                GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_PIPE);
        fclose(report);
        fprintf(stderr, "qemu-console-free-stderr\n");
        return 23;
    }
    registro_apri();
    ci_sono_i_pezzi_indispensabili();
    il_mouse_c_e_e_non_e_legato_alla_console();
    la_riga_del_kernel_e_citata_una_volta_sola();
    la_porta_adb_finisce_nell_inoltro();
    la_risoluzione_diventa_xres_e_yres();
    l_audio_compare_solo_se_acceso();
    un_buffer_troppo_piccolo_ritorna_zero();
    i_percorsi_delle_immagini_sono_sotto_android();
    la_variante_sceglie_le_immagini();
    ogni_percorso_guest_di_vm_necessari_e_negli_argomenti();
    con_gapps_i_necessari_sono_le_immagini_gapps();
    vm_verifica_file_riporta_un_nome_utile_se_manca_qualcosa();
    ogni_stato_ha_la_sua_azione_di_chiusura();
    il_guardiano_distingue_vivo_e_lento_da_fermo();
    il_punto_di_blocco_non_e_il_numero_di_righe();
    il_riavvio_chiude_il_proprio_lettore_prima_di_ruotare();
    qemu_non_crea_console_e_conserva_stderr();
    registro_chiudi();

    printf("test-vm: %d su %d passati\n", totali - fallimenti, totali);
    return fallimenti ? 1 : 0;
}
