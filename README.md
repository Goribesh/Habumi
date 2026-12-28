# Habumi

**Run Android 13 apps on Windows 11 ARM64.**

Habumi is a portable Android environment for ARM64 Windows PCs, currently
targeting Snapdragon systems with a compatible Qualcomm Vulkan driver. It
uses QEMU, a Linux guest kernel and a native display backend. Hardware support
is limited and no general performance guarantee is made.

Under the hood it is QEMU with a display backend written for this project, a
Linux guest kernel built here, and an initramfs that assembles Android without
modifying the vendor images.

---

## Status — read this before you install

The current prerelease is **0.3.0-rc.4** (English runtime/IPC/log names,
JACK disabled to drop `libdb-6.2.dll` / AGPL-3.0, and 80 ms DirectSound host
buffer). It has been packaged and checked on one development PC; that does not
establish compatibility on other devices. Read [KNOWN-ISSUES.md](KNOWN-ISSUES.md)
for remaining limits.

**[KNOWN-ISSUES.md](KNOWN-ISSUES.md) is the full list** of what does not work
yet, ordered by what it costs you. The short version: binaries are unsigned, so
SmartScreen can warn; updates are manual and staged (no automatic background
checks); graphics support initially targets the native Qualcomm Vulkan driver;
and repeated overnight standby/hibernation resume still needs validation. What
would make the project better, and where help is wanted, is in
[ROADMAP.md](ROADMAP.md).

For a source-backed comparison of existing tools and missing product workflows,
see the [BlueStacks feature-gap catalog](docs/BLUESTACKS-FEATURE-GAPS-2026-10-15.md).
It distinguishes the published release from recent isolated-profile development.

Two things that are choices rather than defects: the guest images are **pinned**
to Waydroid OTA commit `026205c747d314865fa18398375ff3b0e7bd7f70` (build `20260927`), because an image that changed by itself would
change the bugs by itself; and **legacy Italian aliases** (`variante` in
`config.txt` and Italian key names in key maps) remain accepted for backwards
compatibility with older profiles, see [Language](#language) below.

**[0.3.0-rc.4 prerelease](https://github.com/Goribesh/Habumi/releases/tag/0.3.0-rc.4)**
builds on `0.3.0-rc.3` (app library, Windows app shortcuts, verified
single-file export, manual staged updater with rollback, variant-switch and
Codec2 playback fixes) by translating the codebase, runtime binary
(`habumi-qemu.exe`), logs (`shell.log`, `serial.log`), and IPC identifiers
(`HabumiShell.*`) to English, disabling the unused JACK audio backend to
eliminate the AGPL-3.0 `libdb-6.2.dll` dependency (104 DLLs total), and
raising the DirectSound host buffer to `80 ms` to eliminate ring-wrap audio
pops. The latest stable release remains
[0.2.3](https://github.com/Goribesh/Habumi/releases/tag/0.2.3). See
[release notes](RELEASE-NOTES.md), the
[RC4 validation record](docs/RELEASE-READINESS-0.3.0-rc.4.md), and the
[RC3 validation record](docs/RELEASE-READINESS-0.3.0-rc.3.md).

If it breaks, send `guest\logs\shell.log`. Previous sessions are
preserved in `guest\logs\archive\`.

## Requirements

| | |
|---|---|
| OS | Windows 11 **ARM64**. Not x86-64: there is nothing here to run on it |
| Disk | allow **12 GB free** for the default GApps images, downloads and initial 4 GiB data image |
| Network | about **1.3 GB** on the default GApps first run — the Android images download themselves |
| Virtualization | the **Windows Hypervisor Platform** feature must be enabled |
| Graphics | a compatible native **Qualcomm Vulkan ICD** installed by the device graphics driver |

`tar.exe`, shipped with Windows 11, is used to extract the downloaded images. It
is a real dependency, not an implementation detail.

## Install

1. Download [Habumi-0.3.0-rc.4.zip](https://github.com/Goribesh/Habumi/releases/download/0.3.0-rc.4/Habumi-0.3.0-rc.4.zip), verify it against `SHA256SUMS.txt`, and unpack it into a new directory.
2. Run **`Habumi.exe`** from the top-level folder. The launcher prepares the native graphics environment.

Use a new directory. Keep older installations and Android data separately.
Launching `runtime\bin\Habumi.exe` directly bypasses launcher setup.

There is nothing to install: no registry entries, no administrator rights, no
services. To uninstall, delete the folder.

On first run Habumi downloads the pinned, read-only GApps and vendor images from
the [Waydroid](https://waydro.id/) project and checks their published hashes.
It creates a new 4 GiB Android data image. The fresh RC3 extraction booted
GApps to ready in 41.516 seconds with a new 4 GiB disk on the development PC.
These measurements describe one development PC.

## What works

RC3 candidate features checked on one development PC:

- **Apps, shortcuts and file export** under `More`: list and launch installed
  Android apps, create Windows shortcuts that wait for Android readiness, and
  export shared-storage files with size and SHA-256 verification
- **Manual staged updates** with rollback and data preservation (no automatic
  background checks)

- **Compact right toolbar** for Android navigation and More actions
- **Settings** for CPU, memory, display size, refresh, density, audio and guest
  scaling. Saves preserve comments and unknown keys; restart to apply settings.
- **Fullscreen** with entry and exit in the always-available More menu
- **On-request screenshots** saved as validated PNG files under Pictures\Habumi
- **Manual rotation and physical touch/keyboard** checked in portrait and
  landscape. App-requested orientation changes remain unverified.
- **Offline data tools** for backup, restore, recovery and diagnostic export;
  grow data from 4 to 16 GiB with software emulation while retaining the
  original until verification
- **Audio playback and input**, through an audio HAL with a 4096-frame ring.
  The measured starvation gaps were fixed; audio during physical interaction
  still needs a controlled check
- **Shared clipboard**, both directions, between Windows and Android
- **Drag and drop** of files, folders and APKs onto the window — they land in
  `/sdcard/Download`; an APK is installed
- **Keyboard mapping** for games: keys become touches, `WASD` becomes a virtual
  stick, profiles live in `runtime\keymaps\` as plain text
- **Two Android variants** — with and without Google apps — stored separately,
  each keeping its own apps and data. One VM runs at a time; switching does
  not erase anything
- **Native Vulkan** through Venus on the Qualcomm driver. The clean package
  enumerated one Vulkan device and presented a valid launcher image. The
  `gpuvkjson` response did not identify a physical-device version, so no GPU
  version claim is made. App and device coverage remains limited.
- **Asynchronous boot checks, shutdown and controls**, including density,
  navigation and guest rotation. A pending ADB client no longer holds the UI
  timer for the duration of the request

## Build from source

Requires MSYS2 with the CLANGARM64 toolchain, a WSL distribution (the initramfs
build needs a real aarch64 Linux), and — for the guest clipboard app — the
Android SDK build-tools and a JDK.

```bash
bash app/scripts/build-shell.sh    # the shell application
bash app/scripts/test-shell.sh     # 15 test suites, no VM needed
```

QEMU is built separately; the patches that add the `winq` display backend are in
`qemu/patches/`, applied on top of QEMU 11.0.3.

The native renderer uses the pinned upstream revision and linear patch set in
`app/scripts/build-native-renderer.ps1`. The corresponding-source bundle and
component manifest accompany the prerelease. See
[RC3 validation](docs/RELEASE-READINESS-0.3.0-rc.3.md) for package checks and
remaining gates.

For repeatable host GPU/CPU and battery measurements, see
[the measurement protocol](qemu/HOST-OVERHEAD.md). The sampler reads counters
without changing the running VM or its settings.

See [CONTRIBUTING.md](CONTRIBUTING.md) for the rules this project holds itself
to — some of them are not obvious and exist because breaking them cost time.

## Language

The user interface, runtime diagnostics, source comments, design documents, this
README, and contributor guides are in **English**. Module paths, binary names
(`habumi-qemu.exe`), log names (`shell.log`, `serial.log`), and IPC names
(`HabumiShell.*`) are English too.

For backwards compatibility with older profiles, the config reader still accepts
the legacy `variante` key, and key maps still accept legacy Italian key-name
aliases. Upstream patch diffs under `qemu/patches/`, `guest/patches/`, and
`research/` retain original context so they continue applying cleanly. Some
internal C identifiers and test assertion messages remain in Italian for now.

This repository starts from a single commit, on purpose: it is a starting point,
not an archive. The reasoning that matters is written where it belongs — next to
the code it explains, and in [KNOWN-ISSUES.md](KNOWN-ISSUES.md) for what is
still wrong.

## License

GPLv2. See [LICENSE](LICENSE).

QEMU is GPL and **our copy is modified**, so the corresponding source offer is
specific rather than vague: QEMU 11.0.3 from the official site, plus the patches
in `qemu/patches/`. Mesa and virglrenderer are modified too, each with its own
patch set under `research/`. [NOTICE.md](NOTICE.md) names every third-party
component, the exact upstream version it starts from, and its license.

The **name** is not covered by the license — see [TRADEMARK.md](TRADEMARK.md).

## Supporting the project

Habumi is free software and will stay that way. If it is useful to you, there is
a sponsor button; there is nothing behind it that you don't already have.
