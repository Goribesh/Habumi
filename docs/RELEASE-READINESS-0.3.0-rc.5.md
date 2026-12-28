# Habumi 0.3.0-rc.5 release candidate and `0.3.0` milestone triage

`0.3.0-rc.5` packages all verified post-RC4 improvements on top of the
`104`-DLL / zero-AGPL `0.3.0-rc.4` runtime:

- **`G01` / `G29` applied GPU & display read-back** (`app/shell/settings.c`,
  `app/release/Profile-SystemInfo.ps1`, `test-profile-system-info.ps1`: `33`
  checks).
- **`H03` asynchronous app-requested orientation sync**
  (`app/shell/orientation.{c,h}`, `test-orientation.c`: `29/29`, `16/16` shell
  suites + IPC passing, live `ROTATION_0 -> ROTATION_90 -> ROTATION_0` verified).
- **`test-export-worker.ps1` PS 5.1 fix** (`PASS: 12` checks).
- **`V02` / `V04` / `V05` checks recorded:** `build-download-test.ps1` +
  `GApps -> Vanilla -> GApps` round-trip, touch-sound-off playback (zero
  `AudioFlinger` underruns), and two consecutive real Windows Modern Standby S0
  cycles (`5m 48s` Lid + `4.5 s` Power Button) on the same QEMU process.

## Reused verified components

Reused byte-identical from `0.3.0-rc.4`:

- `runtime/bin/habumi-qemu.exe` (`B62D3995CD9ECCA3849A18C573DAFC21C617125E28D56E424B57C258766920BA`)
- `runtime/bin/libvirglrenderer-1.dll` (`2AA9097D05B954ED6A509666C8BEC31BDE6426EAB5224C0F441CDCCC8328C091`)
- `runtime/bin/opengl32.dll` (`36C6BEACBD7059F088CB15FC05E460C61BF27A3981AF59DB1233A7E079ED8DEA`)
- `guest/images/kernel-guest-arm64` (`BA6DB93AF147EA5435B8EBD7E47E5086E4E7727924BE0159B3D14C4A7912C1A0`)
- `guest/images/android/initramfs.img` (`33DE655503370BC1A6A2AAA167F582E6104A29D9ADD5D4821185FE5E5BC13F43`)
- `guest/maintenance/maintenance-initramfs.img` (`DBABE4F0075604E5E7F0FC67A1D2A72639877E12E1907C1DBFFDE39153A40401`)

## `0.3.0` stable milestone triage (why this is `rc.5`, not final `0.3.0`)

| Area | Status | Recommendation for `0.3.0` stable |
| --- | --- | --- |
| Runtime license closure (zero AGPL-3.0) | Done (`104` DLLs, `98` license files) | Shipped |
| English codebase, binary/log/IPC names | Done | Shipped |
| Audio playback pops (80 ms DirectSound) | Fixed (`16` vs `86-105` host events; one `52.6 ms` GPU spike dipped to `93%`) | Track >80 ms stalls post-`0.3.0` |
| `G01` / `G29` applied values | Done (`rc.5`) | Shipped |
| `H03` app-requested orientation | Implemented & live-tested (`rc.5`) | Interactive landscape game/touch check recommended |
| `V02` variant switching | Round-trip automated pass | One clean first-run UI download/cancel check |
| `V03` Play Store / real apps | Signed-in install (`Threads` `460.0.0.49.74`), `Home`→resume, empty crash buffer on `rc.5` | Passed basic flow; app updates & broader apps ongoing |
| `V04` microphone capture | ALSA capture node present; user confirmed recorder previously worked | Optional fresh capture measurement |
| `V05` standby / hibernation / multi-PC | 2× S0 standby pass; S4 & issue #3 open | S4 check + mark Surface Pro 12" experimental |
| `V07` themes / multi-monitor DPI | Dark theme & DPI scaling checked | Light / high-contrast live switch check |
| `H04` signing & full copyright audit | Unsigned; `completeAudit: false` | Explicit signed vs unsigned decision + audit/recipes |
| Post-`0.3.0` (`B–E` backlog) | Eco mode, keymap editor, multi-instance, XAPK, camera | Explicitly deferred past `0.3.0` |
