# Known issues

This page describes known limits of
[Habumi 0.3.0](https://github.com/Goribesh/Habumi/releases/tag/0.3.0).
Historical observations are identified as such. Package checks are recorded in
[the 0.3.0 release readiness record](docs/RELEASE-READINESS-0.3.0.md),
[the RC5 readiness and `0.3.0` triage](docs/RELEASE-READINESS-0.3.0-rc.5.md),
[the RC4 validation record](docs/RELEASE-READINESS-0.3.0-rc.4.md), and
[the development checkpoint](docs/DEVELOPMENT-STATUS.md).

## Hardware and boot

**Hardware coverage is limited.** Full feature and performance measurements
come from a Surface Pro 11, Snapdragon X Plus X1P64100, Adreno X1-85. External
Surface Pro 12" reports established additional boot behaviour, but do not
validate every feature on those machines. A first run on other hardware still
needs a report naming the SoC, Windows build and GPU driver.

**Surface Pro 12" (X1P-42) multi-vCPU boot remains intermittent.** Since 0.2.3,
the Hyper-V synthetic-feature grant is enabled by default. The recorded boot
time improved from 81-130 minutes to about two minutes, and six-vCPU boots have
succeeded, but repeated hangs have also been observed. `vcpu=1` in
`runtime\bin\config.txt` is the fallback measured as reliable on the reporting
machine. Retries halve the vCPU count after no serial output, or after repeated
hangs at the same serial position. The shipped default remains `vcpu=6`.

**Issue #3 retry handling is corrected, but the reported CPU slowdown remains
unresolved.** The Surface Pro 12" report describes a slowdown around
`chr_dev_init` and THP with multiple vCPUs. Retry logic now compares normalized
serial progress to avoid an incorrect retry decision, but that does not fix or
explain the underlying slowdown. Raw logs and target-hardware confirmation are
still needed. See [the issue 3 triage record](docs/ISSUE-3-BOOT-TRIAGE.md).

**Older boot-watchdog descriptions are obsolete.** 0.2.1 and earlier could
kill a healthy but slow boot. The current kernel-progress watchdog uses a
60-second grace period, 45 seconds of serial silence and a five-minute ceiling.
Android readiness has a separate 120-second threshold; the shell can continue
waiting while serial output still advances. Messages distinguish a live but
unfinished boot from missing ADB or stopped progress. These thresholds do not
guarantee boot on every machine. See [RELEASE-NOTES.md](RELEASE-NOTES.md) for
the historical 0.2.4 cleanup fixes.

## Android stability and audio

**A historical fresh startup recorded a SystemUI exception.** The earlier clean
20260927 GApps initialization captured an AppOps-related null-pointer exception
in SystemUI; Android subsequently reached a readable Home and accepted
navigation. The RC2 clean boot reached ready without a FATAL, RCU stall or
kernel panic, but one boot does not establish that the historical exception or
other Android faults cannot recur. See the
[RC2 validation record](docs/RELEASE-READINESS-0.3.0-rc.2.md).

Development after 0.3.0-rc.1 reproduced the same exception on another fresh
data image. A new shell check waits for stable SystemUI/compositor PIDs before
marking startup ready. A proposed upstream source null-list guard is recorded;
an isolated Dex prototype subsequently passed one fresh-data boot and a short
codec/storage workload. RC2 includes that compatibility probe in its initramfs;
it is not a verified general fix or an upstream vendor-image change. See
[the startup investigation](docs/ANDROID-STARTUP-READINESS-2026-10-15.md).
The prototype's build gates and runtime limits are in
[the SystemUI probe record](docs/ANDROID-SYSTEMUI-NULL-PROBE-2026-10-15.md).

**Post-initialization GApps testing also recorded background-service ANRs.**
Google Play Services' intent-filter verification receiver and MediaProvider's
external-storage service exceeded Android response deadlines in a subsequent
test boot. The collected SystemUI crash buffer was empty on that boot. Their
cause and recurrence rate are not yet established; they are not repaired by
the new shell readiness check.

A subsequent isolated investigation traced MediaProvider's main-thread wait
to OMX codec enumeration with a declared but missing service. An opt-in
nonblocking lookup prototype restored the Codec2 list and emulated storage;
it remains an experiment, and the published runtime is unchanged. See
[the media startup investigation](docs/ANDROID-MEDIA-STABILITY-2026-10-15.md)
for its exact image constraints and limited test coverage.

**Historical `system_server` crashes remain unresolved.** Recorded crashes
during network activity and package installation restarted the Android framework
and closed running applications. Binder failures reached Java as an uncaught
`RuntimeException`. The exact triggering transaction was not established for
every occurrence, so one common cause has not been proven. This is not a claim
that every current session crashes. If it happens again, capture
`adb logcat -b crash -d` and `adb shell dmesg` before restarting; the active
serial log and its archived sessions are also useful.

**Audio playback improved in `0.3.0-rc.4`; microphone and heavy-load audio
remain open.** The virtio-snd freeze and measured starvation gaps were fixed
with a 4096-frame (`85.3 ms`) HAL ring, and `0.3.0-rc.4` raises the host
DirectSound buffer from 30 ms to 80 ms (`3840` frames) after a matched 48 kHz
continuous WAV A/B eliminated host ring wraps (`100-101%` played across 17/17 s
vs `89-97%` at 30 ms, with audible pops gone on the development PC). Audio under
sustained heavy 3D GPU stalls (>80 ms), touch-sound-off interactive taps,
end-to-end audio latency, and microphone capture remain unvalidated.

## Graphics and window

**Manual rotation and physical input passed RC2 acceptance on one PC.** The
candidate passed portrait and landscape checks with touch and keyboard. This
does not validate app-requested orientation changes, other GPU paths, DPI
transitions or multiple physical monitors. See
[the RC2 validation record](docs/RELEASE-READINESS-0.3.0-rc.2.md).

**Vulkan was checked on one development PC.** The clean RC2 candidate enumerated
one Vulkan device and showed a valid launcher image. Its `gpuvkjson` output was
`[{}]`, so no physical-device identity or version is claimed. Earlier Wild Life
and synthetic-overhead measurements are profile-specific and do not establish
general performance. Other Qualcomm drivers, GPUs and apps remain unverified.

**App-requested orientation sync shipped in `0.3.0-rc.5`; broader app testing
remains open.** Earlier releases defaulted to `mFixedToUserRotation=true`.
`0.3.0-rc.5` adds an asynchronous `mCurrentRotation` watcher
(`app/shell/orientation.c`) that disables `fixed-to-user-rotation` after
startup sync and passed isolated `ROTATION_0 -> ROTATION_90 -> ROTATION_0`
live transitions (`2560x1600` / `1600x2560 at 120 Hz`) with `Aperture` on the
development Surface Pro 11. Broader app/game testing and interactive
touch/mouse verification during automatic transitions remain open.

**The boot animation occupies only part of the screen in the recorded setup.**
Cropping versus scaling still needs verification before changing its dimensions.

**The high-resolution default has a measurable cost.** `guest_scale=yes` is
enabled in the shipped configuration. At 200% scale, 1280x800 logical pixels
become 2560x1600 guest pixels. The latest recorded UI A/B measured a
90th-percentile frame time of 16-18 ms at that resolution versus 7-8 ms at
1280x800, with density adjusted to preserve logical geometry. It did not
establish an improvement in the reported jank rate. The fixed host client also
means guest rendering can be supersampled rather than presented pixel for
pixel. Reducing resolution trades sharpness for drawing cost.

**The recorded roughly 16 ms touch-to-pixel figure includes an estimate.**
Input delivery and frame work were timed, but the final host presentation was
bounded rather than directly measured. It is not an optical end-to-end latency
measurement. The frame budget at the shipped 120 Hz is 8.3 ms.

## Host and lifecycle

**Only one Android variant runs at a time.** Vanilla and GApps profiles have
separate data images and are selected at startup. RC4 keeps stock SystemUI on
the verified Vanilla build, applies the compatibility probe on GApps, and
prevents QEMU from inheriting the image-verification handle. In-place
GApps-to-Vanilla menu replacement passed on RC3, and automated
`GApps -> Vanilla -> GApps` round-trip verification (`v02-switch-test`, 28
December) confirmed strict data isolation and marker preservation alongside
`build-download-test.ps1` (hash, failure cleanup, and cancellation). Live
first-run UI download/cancel/retry dialogs over the network remain open. See
[RELEASE-NOTES.md](RELEASE-NOTES.md).

**Suspend/resume callbacks passed S0 cycles up to 13m 41s; hibernation (S4)
remains open.** In addition to the earlier 2.58-second A5/RC3 S0 check,
`0.3.0-rc.4` resumed cleanly on the same QEMU process (PID `5524`) across two
consecutive real Windows Modern Standby S0 cycles on 28 December: a **5m 48s**
`Lid` cycle (`350.8 s` paused) and a `Power Button`→`Input Mouse` cycle, with
`sys.boot_completed=1`, foreground Home, IPC reconnect, and zero
`AudioFlinger` underruns afterward. `0.3.0-rc.5` also resumed cleanly after an
**821.5 s** (`~13m 41s`) host suspend and shut down cleanly (`5843 ms`).
VM-active hibernation (S4), repeated overnight cycles, interrupted
startup/recovery, and other host hardware remain unvalidated. It also does not
promise that the host is kept awake; no battery or power claim is made. See the
[callback experiment](docs/NATIVE-VULKAN.md) and [async controls
report](docs/NATIVE-VULKAN.md).

**One VM runs at a time.** Vanilla and Google-app variants have separate data
images, but they are alternatives selected at startup. They are not simultaneous
instances. Multi-instance support needs separate mutexes, command pipes, ports
and writable data images; see [ROADMAP.md](ROADMAP.md).

## Packaging and licensing

**Binaries are unsigned; updates are manual.** SmartScreen can warn or block
execution under some policies. RC3 includes a manual staged updater with
rollback in `More > Updates`, but there are no automatic background checks or
signed releases yet.

**The complete copyright and dependency-source audit is unfinished.** All 104
runtime DLLs in the `0.3.0-rc.4` candidate are inventoried in
`app/release/LICENSES/RUNTIME-INVENTORY.json` with all 98 distinct license
references present on disk (zero AGPL-3.0 DLLs remain after disabling JACK),
but per-file copyright and full dependency-source review remain open (see
upstream `gmp` and `lz4` clarifications in `THIRD-PARTY-SUMMARY.md`). See
`app/release/LICENSES/DLL-MSYS2-NOTE.txt` and [NOTICE.md](NOTICE.md).

**The first run depends on Waydroid's image servers.** Android system and vendor
images are downloaded rather than redistributed, with their published hashes
checked before use. Network availability is required on first run.

**Kernel and audio builds are not yet fully reproducible from this repository
alone.**
4096-frame `audio.primary.waydroid.so` is supplied as an overlay binary tied to
the pinned vendor build. There is no complete public rebuild recipe for that
artifact or the pinned kernel build. QEMU build instructions do not close this
gap.

**SELinux labelling remains unfinished.** The compositor and audio HAL overlays
do not yet carry proper SELinux labels.

## Reporting a problem

Include the version, expected and observed behaviour, SoC, Windows build, GPU
driver and `guest\logs\shell.log`. Earlier sessions are kept in
`guest\logs\archive\`; `guest\logs\serial.log` contains guest serial
output. For boot failures, include the configured `vcpu`, the retry counts seen
in the log and whether `vcpu=1` changed the result. Full feature coverage and
successful boot on another machine are separate things worth reporting.
