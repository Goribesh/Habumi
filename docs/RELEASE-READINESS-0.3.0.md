# Habumi 0.3.0 release readiness

`0.3.0` is the first stable release of the native Qualcomm Vulkan / Venus
generation of Habumi, superseding `0.2.3` as the latest stable release and
consolidating `0.3.0-rc.1` through `0.3.0-rc.5` plus the `V07` live theme fix
from `f420ea7`.

## What ships in `0.3.0`

- **Native Qualcomm Vulkan / Venus graphics** with Zink GLES composition,
  compact right toolbar, fullscreen toggle, on-demand validated PNG
  screenshots, offline data management (`backup`/`restore`/`recover`/`grow`
  4 -> 16 GiB via TCG), app library, Windows shortcuts, verified shared-storage
  export, and manual staged updates with rollback.
- **English codebase, runtime, logs, and IPC** (`habumi-qemu.exe`,
  `shell.log`/`serial.log`, `HabumiShell.*`, `app/shell/`). Legacy `variante`
  config key and Italian key-map aliases remain accepted.
- **104-DLL runtime closure with zero AGPL-3.0 dependencies:** QEMU built with
  `--disable-jack` (`Audio drivers: dsound sdl`), dropping `libdb-6.2.dll`,
  `libjack.dll`, `libsystre-0.dll`, and `libtre-5.dll`; `98/98` distinct
  license files present on disk.
- **Audio playback fix (`80 ms` DirectSound buffer):** raised `out.buffer-length`
  from `30000` to `80000` us (`3840` frames < `4096`-frame guest HAL ring),
  eliminating host ring wraps and audible pops on matched 48 kHz continuous WAV
  A/B (`100-101%` played across 17/17 s, zero `AudioFlinger` underruns with
  touch sounds disabled).
- **Applied GPU and display read-back (`G01` / `G29`):** `More > Settings`
  (`app/shell/settings.c`) and `Profile-SystemInfo.ps1` read bounded segments of
  `guest/logs/shell.log` to show actual `GL_RENDERER`, `GL_VERSION`, guest
  resolution, refresh rate, vCPU, memory, GL backend, and variant — never
  inferred from `config.txt` (`33` checks passing).
- **Asynchronous app-requested orientation sync (`H03`):**
  `app/shell/orientation.{c,h}` (`29/29`, `16/16` shell suites + IPC passing)
  disables `fixed-to-user-rotation` after startup sync and polls
  `mCurrentRotation` every `750 ms`, yielding/cancelling on manual commands.
- **Live light, dark, and high-contrast themes (`V07`):** updated
  `app/shell/app-library.c` and `app/shell/file-export.c` to match live system
  theme and high-contrast changes alongside the main window and Settings dialog.
  `app/scripts/test-compact-window.ps1` updated and passing (`30/30`).

## Reused verified components

Reused byte-identical from `0.3.0-rc.4` / `0.3.0-rc.5`:

- `runtime/bin/habumi-qemu.exe` (`B62D3995CD9ECCA3849A18C573DAFC21C617125E28D56E424B57C258766920BA`)
- `runtime/bin/libvirglrenderer-1.dll` (`2AA9097D05B954ED6A509666C8BEC31BDE6426EAB5224C0F441CDCCC8328C091`)
- `runtime/bin/opengl32.dll` (`36C6BEACBD7059F088CB15FC05E460C61BF27A3981AF59DB1233A7E079ED8DEA`)
- `guest/images/kernel-guest-arm64` (`BA6DB93AF147EA5435B8EBD7E47E5086E4E7727924BE0159B3D14C4A7912C1A0`)
- `guest/images/android/initramfs.img` (`33DE655503370BC1A6A2AAA167F582E6104A29D9ADD5D4821185FE5E5BC13F43`)
- `guest/maintenance/maintenance-initramfs.img` (`DBABE4F0075604E5E7F0FC67A1D2A72639877E12E1907C1DBFFDE39153A40401`)

`runtime/bin/Habumi.exe` (30 shell C modules) is recompiled from the `0.3.0`
release tag commit `7989a04` (SHA-256
`BB907CDD0DCA89B2DD698B8BFB6E690E38205304E7F6266523C452B5DCD420FE`, including
`f420ea7` `V07` live theme support).

## Published assets (`0.3.0`, release ID `502097942`)

Published as the latest stable release (unsigned, `prerelease: false`) at
`https://github.com/Goribesh/Habumi/releases/tag/0.3.0`:

- `Habumi-0.3.0.zip`: `e6127fd8bdaab4e928cd6766e2c6720d02d3fa7429fbe85a983dcc39703bf420` (129,769,156 bytes, 353 entries, extracted `--validate` passed with `out.buffer-length=80000`, `Version=0.3.0`, `Prerelease=false`)
- `Habumi-0.3.0-corresponding-source.zip`: `f04504dfae46947f2d3e3532d4e7b934fabc1432093cf190d41f9395cc9792ec` (405,193,559 bytes, 24 entries, 19/19 QEMU overlays verified)
- `SHA256SUMS.txt`: `2e08c2fed252e5e4e2cc2670605249e8dc8ad9f82e29ddb5da5b75216f31c8e0` (187 bytes)

## Validation recorded

- **Shell & script suites:** `build-shell.sh` (`-Wall -Werror`), `16/16`
  `test-shell.sh` suites + IPC, `test-orientation` (`29/29`),
  `test-compact-window.ps1` (`30/30`), `test-profile-system-info.ps1` (`33`),
  `test-export-worker.ps1` (`12`), `build-download-test.ps1`.
- **`V02` variant switching:** automated `GApps -> Vanilla -> GApps` round-trip
  verified stock SystemUI on Vanilla, strict data isolation, and marker
  preservation across clean shutdowns.
- **`V03` Play Store & real app:** signed-in Play Store persisted across close,
  installed `com.instagram.barcelona` (Threads `460.0.0.49.74`, `arm64-v8a`),
  `Home` -> reopen passed with `logcat -b crash` empty, and reopening on
  battery automatically selected `60 Hz`.
- **`V04` audio:** touch-sound-off playback confirmed zero `AudioFlinger`
  underruns and `16` vs `86-105` host events (`80 ms` buffer); ALSA capture
  node present and user confirmed the Android recorder worked previously.
- **`V05` Modern Standby (S0):** consecutive `Lid` (`5m 48s`) and `Power Button`
  (`4.5 s`) cycles passed on `0.3.0-rc.4`, plus an `821.5 s` (`~13m 41s`) host
  suspend resume followed by clean shutdown (`5843 ms`) on `0.3.0-rc.5`.
- **`H03` / `G01` live check:** `ROTATION_0 -> ROTATION_90 -> ROTATION_0`
  (`2560x1600` / `1600x2560 at 120 Hz`) with `Aperture` and exact Adreno X1-85 /
  Mesa 26.2.4 read-back in `Get-HabumiHostDiagnostics`.

## Known limits carried into `0.3.0` (explicitly disclosed)

- **Unsigned binaries (`H04`):** released unsigned; Windows SmartScreen may
  warn until a code-signing identity is configured.
- **License audit scope (`H04`):** all `104` DLLs are inventoried with `98`
  distinct license files on disk and zero AGPL-3.0 DLLs; `completeAudit`
  remains `false` pending per-file copyright and full dependency-source review,
  and public rebuild recipes for the kernel and `audio.primary.waydroid.so`
  overlay remain open. SELinux overlay labeling is unfinished.
- **Hardware coverage (`V05`):** verified on one Surface Pro 11 (`X1P64100`,
  Adreno X1-85). Surface Pro 12" (`X1P-42`, issue `#3`) remains experimental
  (`vcpu=1` fallback).
- **Power states (`V05`):** VM-active hibernation (`S4`) and repeated overnight
  cycles remain unverified (the `28 Dec` S4 event occurred after clean exit).
- **Audio & media (`V04`):** sustained heavy 3D stalls (`>80 ms`) can still
  cause brief dips; no fresh raw microphone capture file was recorded in this
  cycle.
- **Interactive UI edge checks:** live first-run network download/cancel/retry
  dialogs (`V02`), broader Play Store app updates/games (`V03`), and
  interactive touch/mouse across auto-rotated landscape games remain ongoing.
- **Deferred post-`0.3.0`:** `IMPLEMENTATION-PLAN.md` packages `B–E` (Eco mode,
  FPS overlay, keymap editor/gamepad, multi-instance, XAPK, camera bridge),
  investigating the isolated `system_server` `DisplayManagerService` Binder
  `-22` crash clue, and the 20 s forced shutdown observed once during Play
  Store sync.
