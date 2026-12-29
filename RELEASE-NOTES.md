# Release notes

## 0.3.0 — Stable native Qualcomm Vulkan release

First stable release of the native Qualcomm Vulkan / Venus generation of
Habumi, superseding `0.2.3` as the latest stable release and consolidating
`0.3.0-rc.1` through `0.3.0-rc.5` plus the live theme update in `f420ea7`
(released unsigned; see [0.3.0 release readiness](docs/RELEASE-READINESS-0.3.0.md)
for full disclosures):

- **Native Qualcomm Vulkan / Venus graphics**, compact right toolbar,
  fullscreen toggle, on-demand validated PNG screenshots, offline data tools
  (`backup`/`restore`/`recover`/`grow` 4 → 16 GiB via TCG), app library,
  Windows app shortcuts, verified shared-storage export, and manual staged
  updates with rollback.
- **English codebase, runtime, logs, and IPC** (`habumi-qemu.exe`,
  `shell.log`/`serial.log`, `HabumiShell.*`, `app/shell/`). Legacy `variante`
  config key and Italian key-map aliases remain accepted.
- **104-DLL runtime closure with zero AGPL-3.0 dependencies:** QEMU built with
  `--disable-jack` (`Audio drivers: dsound sdl`), dropping `libdb-6.2.dll`,
  `libjack.dll`, `libsystre-0.dll`, and `libtre-5.dll`; `98/98` distinct
  license files present on disk (`completeAudit` remains `false`).
- **Audio playback fix (`80 ms` DirectSound buffer):** raised
  `out.buffer-length` from `30000` to `80000` us (`3840` frames < `4096`-frame
  guest HAL ring), eliminating host ring wraps and audible pops on matched
  48 kHz WAV A/B testing (`100-101%` played across 17/17 s, zero `AudioFlinger`
  underruns with touch sounds disabled).
- **Applied GPU and display read-back (`G01` / `G29`):** `More > Settings` and
  diagnostic export read bounded segments of `guest/logs/shell.log` to show
  actual `GL_RENDERER`, `GL_VERSION`, guest resolution, refresh rate, vCPU,
  memory, GL backend, and variant (`33` checks passing).
- **Asynchronous app-requested orientation sync (`H03`):**
  `app/shell/orientation.{c,h}` (`29/29`, `16/16` shell suites + IPC passing)
  disables `fixed-to-user-rotation` after startup sync and polls
  `mCurrentRotation` every `750 ms`, yielding/cancelling on manual UI commands.
- **Live light/dark/high-contrast themes (`V07`):** updated
  `app/shell/app-library.c` and `app/shell/file-export.c` to follow live system
  theme and high-contrast changes (`test-compact-window.ps1`: `30/30` passing).
- **Verified checks:** `GApps -> Vanilla -> GApps` round-trip (`V02`),
  signed-in Play Store install/resume of `Threads` (`460.0.0.49.74`, `V03`),
  Modern Standby S0 resumes up to `821.5 s` (~13m 41s) with clean shutdown
  (`V05`), and battery startup selecting `60 Hz`.

Open limits carried into `0.3.0`: unsigned binaries (SmartScreen warning),
incomplete per-file copyright audit (`completeAudit: false`) and missing public
kernel/audio-HAL rebuild recipes, unfinished SELinux overlay labeling,
VM-active S4 hibernation unverified, Surface Pro 12" issue `#3` experimental,
and sustained `>80 ms` GPU-stall audio dips.

Published assets and SHA-256 digests (`0.3.0`, release ID `502097942`, build
commit `7989a04`):

- `Habumi-0.3.0.zip`: `e6127fd8bdaab4e928cd6766e2c6720d02d3fa7429fbe85a983dcc39703bf420` (129,769,156 bytes)
- `Habumi-0.3.0-corresponding-source.zip`: `f04504dfae46947f2d3e3532d4e7b934fabc1432093cf190d41f9395cc9792ec` (405,193,559 bytes)
- `SHA256SUMS.txt`: `2e08c2fed252e5e4e2cc2670605249e8dc8ad9f82e29ddb5da5b75216f31c8e0` (187 bytes)

QEMU (`habumi-qemu.exe`, `--disable-jack`), `initramfs.img`,
`maintenance-initramfs.img`, `kernel-guest-arm64`, `libvirglrenderer-1.dll`,
and `opengl32.dll` are reused byte-identical from `0.3.0-rc.4` / `0.3.0-rc.5`.
`runtime/bin/Habumi.exe` (30 modules) is rebuilt from the `0.3.0` release tag.

## 0.3.0-rc.5 — Applied GPU/display read-back, app-requested rotation, and V02/V04/V05 checks

Published as an unsigned experimental prerelease
([Habumi 0.3.0-rc.5](https://github.com/Goribesh/Habumi/releases/tag/0.3.0-rc.5),
build commit `b477f2e`) building on `0.3.0-rc.4` (`104` DLLs, zero AGPL-3.0,
English runtime/IPC/logs, `80 ms` DirectSound host buffer):

- **Applied GPU and display read-back (`G01` / `G29`):** `More > Settings`
  (`app/shell/settings.c`) and diagnostic export
  (`app/release/Profile-SystemInfo.ps1`) now read bounded head/tail segments of
  `guest/logs/shell.log` to display actual `GL_RENDERER`, `GL_VERSION`, guest
  resolution, refresh rate, vCPU, memory, GL backend, and variant — never
  inferred from `config.txt` when the log is absent (`test-profile-system-info`:
  `33` checks passed).
- **Asynchronous app-requested orientation sync (`H03`):** new
  `app/shell/orientation.{c,h}` module (`test-orientation`: `29/29`, total
  `16/16` shell suites + IPC passing) disables `fixed-to-user-rotation` after
  startup sync and polls `mCurrentRotation` every `750 ms`, yielding/cancelling
  on manual UI commands. Verified live on `ROTATION_0 -> ROTATION_90 ->
  ROTATION_0` (`2560x1600` / `1600x2560 at 120 Hz`) with `Aperture`.
- **Expanded validation (`V02` / `V04` / `V05`):**
  - `V02`: `build-download-test.ps1` passed (hash, failure cleanup, cancel) and
    automated `GApps -> Vanilla -> GApps` round-trip confirmed stock SystemUI
    on Vanilla, strict data isolation, marker preservation, and clean shutdowns.
  - `V04`: touch-sound-off audio check confirmed zero `AudioFlinger` underruns
    and `16` vs `86-105` `snd-host` events (with one isolated `52.6 ms` GPU
    stall dip to `93% played`).
  - `V05`: two consecutive real Windows Modern Standby S0 cycles passed on the
    same `habumi-qemu.exe` process (`5m 48s` Lid + `4.5 s` Power Button).
- **Test reliability:** hardened `app/scripts/test-export-worker.ps1` for
  Windows PowerShell 5.1 native `stderr` (`PASS: 12` checks).

Published assets and SHA-256 digests (`0.3.0-rc.5`, build commit `b477f2e`):

- `Habumi-0.3.0-rc.5.zip`: `8ed5b89de2df3f4484163a7e2f4e3baabd788dcd673e11026f413c9d4163d47f` (129,768,391 bytes)
- `Habumi-0.3.0-rc.5-corresponding-source.zip`: `bdb6841544255d519f0044012ef9819cba40a4cdd64ef970d93da3bfb250513a` (405,188,389 bytes)
- `SHA256SUMS.txt`: `41fe75fe800ba1f2d74e712ce2dc2760239008460f1d1a0054f6939a77477084` (197 bytes)

QEMU (`habumi-qemu.exe`, `--disable-jack`), `initramfs.img`,
`maintenance-initramfs.img`, `kernel-guest-arm64`, `libvirglrenderer-1.dll`,
and `opengl32.dll` are reused byte-identical from `0.3.0-rc.4`. See
[RC5 readiness and `0.3.0` triage](docs/RELEASE-READINESS-0.3.0-rc.5.md) and
[development status](docs/DEVELOPMENT-STATUS.md).

## 0.3.0-rc.4 — English codebase/IPC cleanup, AGPL removal and 80 ms audio buffer

Published as an unsigned experimental prerelease
([Habumi 0.3.0-rc.4](https://github.com/Goribesh/Habumi/releases/tag/0.3.0-rc.4),
build commit `6c1343f`) following `0.3.0-rc.3`:

- **AGPL-3.0 dependency removed:** QEMU is now built with `--disable-jack`
  (`Audio drivers: dsound sdl`). The runtime closure drops from 108 to **104
  DLLs**, eliminating `libjack.dll`, `libdb-6.2.dll` (`AGPL-3.0-or-later`),
  `libsystre-0.dll`, and `libtre-5.dll` (98 distinct license files present on
  disk; zero AGPL-licensed DLLs remain).
- **English codebase, runtime, logs and IPC:** renamed `qemu-nostro.exe` to
  `habumi-qemu.exe`, logs to `shell.log`/`serial.log`, IPC pipes/mutex/class to
  `HabumiShell.{instance,close,commands}`, `app/guscio/` to `app/shell/`, and
  Italian module filenames and comments across `app/shell/`, `qemu/ui-winq/`,
  `guest/`, scripts, and docs. Legacy compatibility remains for the `variante`
  config key and Italian key-map aliases.
- **Important pairing note:** `Habumi.exe` and `habumi-qemu.exe` share the
  renamed `HabumiShell.*` IPC identifiers and must always be updated/packaged
  together.
- **DirectSound buffer fix (`80 ms`):** raised QEMU's DirectSound host buffer
  from `30000` to `80000` us (`3840` frames, safely below the `4096`-frame /
  `85.3 ms` guest HAL ring) in `app/shell/vm.c`. On a matched 48 kHz continuous
  WAV A/B test, `winq-mix/s` `played` improved from `89–97%` (ring wraps on
  14–52.5 ms host/GPU gaps causing audible pops) to `100–101%` across 17/17 s
  with zero drops, `write_zero=0`, and audible pops removed.
- **Packaging fixes:** updated `app/scripts/prepare-native-release.ps1` module
  list to English filenames, removed the four dropped DLLs from
  `app/release/contenuto-native.txt`, updated `app/release/LICENSES/` to 104
  DLLs, and hardened `guest/scripts/build-app-list.ps1` for Windows PowerShell
  5.1 native stderr handling.

Prepared assets and SHA-256 digests (`0.3.0-rc.4`, build commit `6c1343f`):

- `Habumi-0.3.0-rc.4.zip`: `ea59d7ffe52cdda69b9500651d7ac466ad0e8008efaf3411027aba2c25e94ccd` (129,764,595 bytes)
- `Habumi-0.3.0-rc.4-corresponding-source.zip`: `aea09d70ebdcae7e9f98a59b4951c395059fa1c8013dd051f44e4dcb80110a0f` (405,177,132 bytes)
- `SHA256SUMS.txt`: `da08f79447a94a1796acbae155e5ff20fa9d131a7d04e3ba7ba74589648ee8ea` (197 bytes)

Android `initramfs.img`, `maintenance-initramfs.img`, `kernel-guest-arm64`,
`libvirglrenderer-1.dll`, and `opengl32.dll` are reused byte-identical from
`0.3.0-rc.3` (shell script changes in `guest/scripts/` relative to `4b7ef33`
are comment-only). Interactive validation confirmed `dsound` speaker playback
(pop-free with the 80 ms buffer) and graceful window `X` shutdown
(`HabumiShell.close` -> `reboot: Power down`, QEMU exit in `5266 ms`, 0 orphan
processes). Code signing, repeated/long standby and hibernation, microphone
capture, signed-in Play Store use, broader hardware coverage, and full
copyright/dependency-source auditing remain open. See
[RC4 readiness](docs/RELEASE-READINESS-0.3.0-rc.4.md) and
[development status](docs/DEVELOPMENT-STATUS.md).

## 0.3.0-rc.3 — A4 desktop workflows, variant switch and playback fixes

Published as an experimental unsigned prerelease (tag `0.3.0-rc.3`, build commit
`4b7ef33`). This release consolidates the A4 desktop workflows and resolves
variant-switching and video-playback blockers found during A5 verification:

- **Apps, shortcuts and file export:** launch installed Android apps from
  `More > Apps`, create Windows shortcuts that wait for Android readiness, and
  export a shared-storage file with size and SHA-256 verification.
- **Manual staged updater:** check the selected release channel manually from
  `More > Updates`. Replacement software is staged and verified before swap,
  with rollback preserved and Android data/settings/keymaps untouched. No
  automatic background updates are included.
- **Variant switching:** guest init keeps stock SystemUI on the verified
  Vanilla image and retains the matching compatibility probe on GApps. The
  asynchronous SHA-256 reader now opens images with non-inheritable Windows
  handles so QEMU cannot lock an inactive image during replacement.
- **Video playback:** the pinned OMX probe now makes `IOmx::getService()`
  nonblocking alongside `IOmxStore` (`--playback`), unblocking H.264/AAC
  playback through Codec2 on both variants.
- **Packaging and signing recipe:** reproducible initramfs rebuild via
  `guest/scripts/rebuild-a5-initramfs.py` and optional timestamped
  Authenticode signing parameters in `app/scripts/prepare-native-release.ps1`
  for `Habumi.exe`, `runtime/bin/Habumi.exe` and `runtime/bin/habumi-qemu.exe`.

Published assets and SHA-256 digests (`0.3.0-rc.3`):

- `Habumi-0.3.0-rc.3.zip`: `85f735e4ebf6ad5014f9e0656396766bb3a1e6ff297e98e76d28d26a6bee7111` (134,113,213 bytes)
- `Habumi-0.3.0-rc.3-corresponding-source.zip`: `f2609366b9fa41e1f500b888994aef29445d5900baa97ea3f744a7a90ee80629` (405,222,411 bytes)
- `SHA256SUMS.txt`: `e982d1629e5815905e59812ae8368ea0d14d94dd3a43b9a58fc0a4610dc46018` (199 bytes)

Development PC checks passed fresh extraction GApps boot (41.516 s, 4 GiB data),
AVC/AAC regression clip playback (361 frames, 2 drops), Windows Core Audio
session signal delivery, bidirectional Unicode clipboard transfer, one 2.58 s
Modern Standby S0 cycle, in-place GApps-to-Vanilla replacement, and staged RC2
to RC3 update/rollback across 353 software targets. Code signing, repeated/long
standby and hibernation, microphone capture, signed-in Play Store use, broader
hardware coverage and full copyright/dependency-source auditing remain open. See
[RC3 readiness](docs/RELEASE-READINESS-0.3.0-rc.3.md) and
[development status](docs/DEVELOPMENT-STATUS.md).

## 0.3.0-rc.2 — A2 data tools and A3 interface

This prerelease includes a compact Android window with a thin right toolbar.
More provides settings, fullscreen, screenshot capture and data maintenance.
Settings cover CPU, memory, guest dimensions, refresh limits, density, audio
and guest scaling. They save atomically while preserving comments and unknown
keys; restart Habumi to apply them. Startup config lists requested settings,
not GPU-applied values. The graphics backend is fixed to native Vulkan.
Screenshots are on-demand validated PNG files saved to Pictures/Habumi.

Offline data maintenance provides backup, restore, recovery, diagnostics and
grow-only 4-to-16-GiB capacity using TCG. Growth verifies a staged copy and
retains the original. These operations require the matching pinned system and
vendor images; image migration is not provided.

The fresh 347-entry RC2 candidate package created a new 4 GiB data image using
the pinned read-only GApps and vendor images. It reached Android ready in
51.578 seconds at density 426 and 1600x2560, presented a valid launcher PNG,
and shut down normally in 5.500 seconds. One Vulkan device was enumerated;
`gpuvkjson` returned `[{}]`, which does not establish a physical GPU version.
Navigation passed. No FATAL, RCU stall or kernel panic was observed in this run.

The development build passed 13 shell suites / 702 checks and 57 focused A3
checks, plus screenshot failure cases. Manual acceptance passed fullscreen
entry and exit, screenshots, rotation, and physical touch and keyboard in both
orientations. The settings UI saved 90 Hz; the first close took 5.547 seconds.
After restart, the QEMU log confirmed 90 Hz and Android reached ready in
36.000 seconds. The second close took 4.500 seconds; settings were atomically
restored to 120 Hz while preserving an unknown key and comment. The profile
was left offline. These checks do not establish behavior on other hardware.

Issue #3 retry logic has been corrected, but the reported target-CPU slowdown
around `chr_dev_init` and THP remains unresolved and needs raw logs and hardware
confirmation. The original hardware-watchdog trigger is unknown. Other devices,
overnight use and hibernation remain unvalidated. Binaries are unsigned, the
full dependency/license inventory is incomplete, and the A4 updater is not
implemented. No general performance or battery-life guarantee is made.

## Historical — 0.3.0-rc.1 native Vulkan prerelease

This prerelease introduces native Qualcomm Vulkan through Venus;
GLES rendering and window composition use Zink. On the development machine,
Android booted, visible frames were presented and 3DMark Wild Life completed
with the user confirming that the 3D scenes were visible. The benchmark UI
reported “Maxed out”; its internal score is not an official comparative score.
This is a test-profile result, not broad hardware coverage or a guarantee for
other applications. The packaged candidate passed a clean-data installation
using verified official GApps/vendor images and a final reboot on the
maintainer's PC. The final reboot reached readiness in 27.656 seconds at
1600x2560; normal shutdown completed in 5.016 seconds. All 332 runtime ZIP
entries and final archive checksums were verified.

**Start Vulkan builds only through `Start.cmd`**, which invokes
`Start-Habumi.ps1` to select the native ICD and set the process environment.
Do not launch `runtime\\bin\\Habumi.exe` directly: it bypasses that setup.
The expected initial profile is GApps, an 800x1280 logical display at density 426
(1600x2560 guest framebuffer at 200% Windows scale),
120 Hz on AC and 60 Hz on battery, with a new 4 GiB data image. The 16 GiB data
image used in a local test profile is not part of this release target.

Install into a new, separate directory. The package does not include a user's
Android data; system/vendor images are downloaded and checked against their
published hashes. Do not overwrite an older installation or reuse its data
image for this candidate.

Initial graphics scope is Qualcomm Snapdragon Windows ARM64 with a compatible
native Vulkan ICD. If the required ICD is unavailable, startup should report a
clear error rather than silently selecting software rendering. The host Mesa
26.2.4 Zink build is based on the pinned `mmozeiko/build-mesa` asset; the
machine's stock driver is not redistributed. Other GPUs and hardware remain
unverified.

Async startup, shutdown, navigation, density and guest rotation passed live
test-profile checks. Thirteen public shell suites (648 checks) and 133 async
control checks passed. A normal test-profile shutdown completed in about five
seconds. A suspend/resume callback was observed, but repeated hibernation
reliability has not been established; callback handling is experimental and
opt-in. A clean-data packaged boot and normal shutdown passed locally.

An archived synthetic Vulkan prototype estimated 9.2% median frame-time
overhead, with an uncertainty interval crossing 10% and no confirmed FPS gain.
It was not adopted as a product optimization. No battery or energy benefit is
claimed. Signing, an updater, broader hardware coverage and a complete runtime
dependency and copyright audit remain outstanding. All runtime DLLs now have
license text references, and ADB 37.0.0-14910828 matches the installed SDK
byte-for-byte. The release includes the corresponding-source archive for the
project, patched QEMU, Linux kernel and native renderer.

A SystemUI AppOps null-pointer exception occurred during fresh initialization;
Home recovered and navigation passed. Repeated overnight standby/hibernation,
other hardware, Google sign-in, first-run download dialogs and a full variant
switch in both directions still need validation. These limits are recorded in
[the release validation record](docs/RELEASE-READINESS-0.3.0-rc.1.md).

## Historical — unreleased changes after the prepared 0.2.4 archive

The following entries record the state and tests from the 0.2.4 preparation
period. Statements about local installation, the running process or whether an
archive had been rebuilt apply only to that historical period; see the current
0.3.0-rc.2 section above for the current prerelease status.

ARM WHPX exit statistics and periodic program-counter probes now require
`WINQ_WHPX_STAT=1`. Normal runs skip their counters/timings, statistic-thread
initialization and ten-second diagnostic vCPU cancels. Hyper-V synthetic
features and rendering settings are unchanged. The disabled path booted
Android on the development Surface Pro 11, and opt-in was verified in a
diskless WHPX VM. CPU/GPU energy savings and other-hardware behavior remain
unmeasured.

`WINQ_PRESENT_DIAG=1` enables presentation-only host timing without the broader
GPU probes. Reports include elapsed window duration and a new PowerShell
summarizer checks totals and computes frame-weighted stage means. Three fixed
scene samples at 120 Hz measured 0.164-0.169 ms per presentation callback;
about 95% of this host time was inside `SwapBuffers`. These are host call
times, not GPU time or the percentage of virtualization overhead.

The display safety timer now backs off from 5 ms to 30 ms after 250 ms without
input, commands or new frames. Event-driven input wakeups remain immediate;
new activity restores the fast timer. The first command on the shell's pipe
after idle can wait up to 30 ms. A paused synthetic frontend A/B confirms
fewer timer callbacks, about 181-182/s versus 32.7/s. Battery savings and
Android/game responsiveness remain to be measured in matched live runs.

The optional `battery_hz` configuration selects the advertised refresh when
starting Android on battery. The supplied configuration uses 60 Hz on battery
and keeps 120 Hz on AC, without changing resolution. Lower explicit `hz`
values are preserved; missing/zero `battery_hz` keeps the previous behavior.
Power-source changes during a running VM take effect at the next VM start.
These local binaries were installed without stopping the existing session;
the current running processes still use the preceding build. No release
archive was rebuilt or published.

User-facing English text is now consistent across the shell menus, download
and transfer dialogs, configuration diagnostics, key-map errors, QEMU/WHPX
diagnostics and the guest's custom audio messages. Sizes and elapsed times use
a decimal point. New key maps save English key names such as `SPACE` and
`ENTER`; existing Italian key-name aliases remain readable. `--arguments`
is available alongside the existing `--argomenti` diagnostic option.

QEMU's additional diagnostic translations are carried in
`qemu/patches/qemu-user-messages-english.patch`, applied after the functional
and diagnostic patch series. The kernel patch script also migrates message
text in already patched source trees. Source comments and internal identifiers
keep their established names.

Variant restarts could fail even after QEMU exited: the shell kept its own
serial reader open while trying to rotate the log. The reader is now closed
before rotation. The stale-log safety check remains in place for files held
by another process.

Saving a variant now uses the same `variant` key as the reader. Legacy
`variante` entries and duplicate variant entries are removed while preserving
the other settings and the separate Android data images.

Windows regression tests reproduce the file-sharing failure, verify log
rotation after closing the reader, and reload both variant selections from
the rewritten configuration. All 13 shell test suites passed. A rebuilt shell
booted the local GApps installation to Android readiness in about 49 seconds
and the Android home screen was observed. This is a boot check, not a Google
sign-in or application compatibility test. A full UI switch in both directions
remains pending: the local development images differ from the official hashes,
so the menu would first download replacement images.

The English shell, QEMU and kernel were rebuilt and installed locally.
All 13 shell suites passed (645 checks in development, 638 in the public
source tree), as did the four winq suites. The full QEMU patch series was
applied to pristine 11.0.3 sources and reproduced the four translated source
files. The rebuilt kernel's translated message strings and the kernel patch
script's idempotence were checked. With the updated binaries, GApps reached
Android readiness in 25.8 seconds and the home screen was observed; the
variant menu and `--config` output were verified in English. Runtime settings
were preserved. This does not establish new hardware or app coverage.

These corrections do not modify the existing `Habumi-0.2.4.zip` archive.

## 0.2.4 — prepared candidate

The archive has been prepared and locally exercised. As of October 5, 2026,
0.2.4 has not been published as a GitHub release; the latest downloadable
release is [0.2.3](https://github.com/Goribesh/Habumi/releases/tag/0.2.3).
These notes describe the prepared candidate and the corresponding source fixes.

Abruptly terminating the shell could leave QEMU running, holding the clipboard
port and session logs. A detached ADB server could also inherit log handles and
prevent the next startup even after both Habumi and QEMU had exited.

The candidate addresses that chain:

- QEMU belongs to the shell's job object and is killed when that job closes.
- Clipboard sockets and long-lived log handles are made non-inheritable.
- Startup refuses a failed serial-log rotation rather than reading an old
  session as evidence of a healthy new boot.
- Android-readiness timeout messages distinguish missing ADB, continuing
  serial progress and a boot that has stopped making progress.

Recorded local validation includes consecutive boots of 27 and 22 seconds
with the same ADB server alive between them, and a packaged-binary boot of
28 seconds with clean shutdown. This does not establish new hardware coverage
or resolve the multi-vCPU limitation on Surface Pro 12".

Candidate archive: `Habumi-0.2.4.zip`.

```text
sha256 30943f7ba3f3f1cc20d2b6d60ab78ea86ff623adbc2b28ab2f7d360d1fdf4ae6
```

Documentation and source changes after packaging do not update an existing
archive. A future package must be checked against the sources it actually ships.

## 0.2.3

Enabled the Hyper-V synthetic-feature grant by default and retuned the boot
watchdog using external Surface Pro 12" measurements: 60 seconds of grace,
45 seconds of serial silence and a five-minute kernel-progress ceiling.
Diagnostic logging and a new boot animation were also included. Boot improved
substantially on the reporting hardware; intermittent multi-vCPU hangs remain.
