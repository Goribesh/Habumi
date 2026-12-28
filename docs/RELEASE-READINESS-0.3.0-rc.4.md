# Habumi 0.3.0-rc.4 release candidate

`0.3.0-rc.4` builds on `0.3.0-rc.3` with two focused improvements:

- **Zero AGPL-3.0 runtime DLLs.** QEMU is rebuilt with `--disable-jack`
  (`Audio drivers: dsound sdl`), dropping `libjack.dll`, `libdb-6.2.dll`
  (`AGPL-3.0-or-later`), `libsystre-0.dll`, and `libtre-5.dll`. All **104/104**
  DLLs in `runtime/bin` match `app/release/LICENSES/RUNTIME-INVENTORY.json` by
  SHA-256, with all **98/98** distinct license files present on disk.
- **English codebase, runtime, logs, and IPC.** Binaries (`habumi-qemu.exe`),
  logs (`shell.log`, `serial.log`), IPC identifiers (`HabumiShell.*`), module
  directories (`app/shell/`), filenames, scripts, docs, and source comments are
  in English. Legacy compatibility remains for the `variante` config key and
  Italian key-map aliases.

Because the IPC pipe and mutex names changed from `AndroidRuntimeGuscio.*` to
`HabumiShell.*`, **`Habumi.exe` and `habumi-qemu.exe` must always be deployed
together.**

## Reused verified components

The following components are reused byte-identical from `0.3.0-rc.3` (diffs in
`guest/scripts/android-initramfs-init.sh`, `build-maintenance-initramfs.sh`,
and `maintenance-init.sh` since `4b7ef33` are comment-only):

- `guest/images/android/initramfs.img` (`33DE655503370BC1A6A2AAA167F582E6104A29D9ADD5D4821185FE5E5BC13F43`)
- `guest/maintenance/maintenance-initramfs.img` (`DBABE4F0075604E5E7F0FC67A1D2A72639877E12E1907C1DBFFDE39153A40401`)
- `guest/images/kernel-guest-arm64` (`BA6DB93AF147EA5435B8EBD7E47E5086E4E7727924BE0159B3D14C4A7912C1A0`)
- `runtime/bin/libvirglrenderer-1.dll` (`2AA9097D05B954ED6A509666C8BEC31BDE6426EAB5224C0F441CDCCC8328C091`)
- `runtime/bin/opengl32.dll` (`36C6BEACBD7059F088CB15FC05E460C61BF27A3981AF59DB1233A7E079ED8DEA`)

## Verified checks (unsigned candidate)

- Clean QEMU 11.0.3 rebuild (`--disable-jack`, English `qemu/ui-winq/` overlays
  + `habumi-session.h`): SHA-256
  `B62D3995CD9ECCA3849A18C573DAFC21C617125E28D56E424B57C258766920BA`.
- `app/scripts/build-shell.sh` (`-Wall -Werror`), `test-shell.sh` (15 suites +
  IPC), `test-session.sh` (16/16), `test-compact-layout.sh`, and 5/5 `winq`
  unit tests passed.
- Isolated smoke boot with fresh 4 GiB GApps data disk:
  - `Habumi.exe --validate` exited `0`.
  - Created `guest/logs/shell.log` and `guest/logs/serial.log`.
  - `sys.boot_completed=1` (~36 s serial) and shell ready at `44.047 s`.
  - Live `habumi-qemu.exe` loaded 229 modules (`libdb-6.2.dll`: false,
    `libjack.dll`: false).
  - Clipboard connected; `\\.\pipe\HabumiShell.commands` synchronized rotation
    (`1600x2560 at 120 Hz`).

## Open gates before publishing / promoting

- **Interactive candidate check (pending):** verify physical `dsound` audio
  audibility, UI/input, and graceful close via the window `X` button
  (`HabumiShell.close` -> `reboot: Power down`, zero orphan processes).
- **Still open for `0.3.0` stable:** code signing (or explicit unsigned
  decision), full per-file copyright/dependency-source audit (`completeAudit:
  false`), public rebuild recipes for kernel and `audio.primary.waydroid.so`,
  SELinux overlay labeling, signed-in Play Store, microphone capture,
  repeated/longer Modern Standby and hibernation, and broader Snapdragon
  hardware coverage (including Surface Pro 12" multi-vCPU issue #3).
