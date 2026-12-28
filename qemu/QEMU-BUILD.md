# Building QEMU 11.0.3 from source

Gate for the host-window plan: before writing the `-display winq` backend
(which lives inside QEMU and cannot be added to a packaged binary), we had to
prove that a source build **with zero modifications** boots Android just like
the pacman binary (`mingw-w64-clang-aarch64-qemu 11.0.3-1`). This document
records how, with which dependencies, how long it takes, and every pitfall hit.

Script: `qemu/scripts/build-qemu.sh`.

## Toolchain

MSYS2 **CLANGARM64** (not MINGW64/UCRT64/CLANG64): it is the only subsystem
whose compiler emits native ARM64 code on this machine, since MSVC here lacks
an ARM64 target. Verify with:

```
clang -dumpmachine   ->  aarch64-w64-windows-gnu
```

Always launch the script like this:

```
MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash qemu/scripts/build-qemu.sh"
```

## Pacman dependencies

Most dependencies were already installed via `mingw-w64-clang-aarch64-qemu`
(virglrenderer, SDL2, glib2, pixman, spice, libslirp, usbredir, libepoxy,
angleproject, meson, ninja, python). **One dependency was missing** and had to
be installed manually:

```
pacman -S --needed diffutils
```

`diffutils` lives in the **msys** repo (no `mingw-w64-clang-aarch64-` prefix)
because it supplies `diff` for the MSYS environment. It is required because
`tests/qapi-schema/meson.build:226` invokes `diff` during `configure` **even if
`tests/` is never built**. Without it, `configure` fails halfway with:

```
../tests/qapi-schema/meson.build:226:7: ERROR: Program 'diff' not found or not executable
```

The script checks for `diff` before downloading or extracting anything.

## `configure` options and why

```
./configure \
    --prefix=/clangarm64 \
    --bindir=bin \
    --with-suffix=qemu \
    --target-list=aarch64-softmmu \
    --enable-virglrenderer \
    --enable-opengl \
    --enable-sdl \
    --enable-whpx \
    --disable-jack \
    --disable-docs \
    --disable-guest-agent
```

- **`--target-list=aarch64-softmmu`**: the only target needed. Other targets
  would triple build time without benefit since this project emulates aarch64.
- **`--enable-virglrenderer` `--enable-opengl` `--enable-sdl`**: virglrenderer
  for Venus, opengl for GL, sdl for A/B comparison against `-display sdl`.
- **`--enable-whpx`**: the hypervisor accelerator used by the project
  (`-accel whpx`).
- **`--disable-jack`**: Habumi uses `dsound` only; disabling JACK removes
  `libjack.dll` and its transitive `AGPL-3.0-or-later` dependency
  `libdb-6.2.dll` (plus `libsystre-0.dll` and `libtre-5.dll`).
- **`--disable-docs`**: generated docs are unnecessary for validation builds.
- **`--disable-guest-agent`**: **mandatory on this toolchain**. `qga` needs
  `windmc` to compile `.mc` resource messages, and `windmc` does not exist in
  any MSYS2 repo (checked via `pacman -F windmc` after `pacman -Fy`). Left at
  `auto`, `configure` fails with:
  ```
  ../qga/meson.build:107:11: ERROR: Program 'windmc' not found or not executable
  ```
- **`--prefix=/clangarm64` `--bindir=bin` `--with-suffix=qemu`**: the most
  deceptive pitfall because the error message lies. See below.

### An option that does not exist

An early draft listed `--disable-tests`. **That option does not exist in QEMU
11.0.3** (neither `configure --help` nor `meson_options.txt` accepts it, and
passing it produces `ERROR: unknown option --disable-tests`). It is unnecessary
anyway because we ask `ninja` only for `qemu-system-aarch64.exe`.

## The romfile trap: why `--prefix`, `--bindir`, `--with-suffix` are all needed

**Symptom** when booting Android with a build using only `--prefix=/clangarm64`:

```
habumi-qemu.exe: -device virtio-net-pci,netdev=n0: failed to find romfile "efi-virtio.rom"
```

The message **misleads**: the file really exists in `runtime/share/qemu/`. The
bug is where QEMU looks for it. At runtime QEMU computes the **relative** path
between `CONFIG_BINDIR` and `CONFIG_QEMU_DATADIR` from the executable folder.
`configs/meson/windows.txt` (always loaded by meson on Windows) sets:

```
[built-in options]
bindir = ''

[project options]
qemu_suffix = ''
```

With an empty `bindir`, the relative path to `share/` becomes `share/` without
`..`, so QEMU searches `runtime/bin/share` instead of `runtime/share`.
`--prefix` alone leaves those two empty:

```
CONFIG_BINDIR        "C:/msys64/clangarm64/."
CONFIG_QEMU_DATADIR  "C:/msys64/clangarm64/share/"
```

**Fix:** `--bindir=bin --with-suffix=qemu` override both defaults and restore
the MSYS2 layout:

```
CONFIG_BINDIR        "C:/msys64/clangarm64/bin"
CONFIG_QEMU_DATADIR  "C:/msys64/clangarm64/share/qemu"
```

We never run `ninja install`, so these values only control compiled-in layout
and never touch pacman files.

**One-second verification without booting Android:**

```
runtime/bin/habumi-qemu.exe -L help
```

Must print `...runtime\bin/../share/qemu` and
`...runtime\bin/../share/qemu-firmware`.

**Pitfall in the check itself:** running `-L help` on `build/qemu-system-aarch64.exe`
prints `build/qemu-bundle/msys64/clangarm64/share/qemu` — QEMU's convenience
mechanism when running directly from its build tree. Always check the copy
installed in `runtime/bin/`.

## Excluding `roms/` and `tests/lcitool/`: mandatory, not an optimization

**A full extraction of the tarball without exclusions fails on this machine.**
The first version of the script exited with status 2 due to 24 uncreated
symlinks under `roms/` and `tests/lcitool/`. With `set -e`, that halted the
script before reaching `configure`.

Cause (verified with `tar -tvf`): the tarball contains **72 symlinks** (42 in
`roms/`, 16 in `tests/`, 7 in `subprojects/`, 7 in `rust/`), all pointing to
files that exist in the archive. On MSYS2 without native symlink privileges
(no Developer Mode, non-admin), symlink creation falls back to **hard links**,
which require the target to already exist on disk when `tar` processes the
entry — an archive ordering issue.

Why excluding them is safe:

- **`roms/`** holds sources to rebuild firmware (SeaBIOS, u-boot, edk2,
  skiboot...). Prebuilt blobs used at runtime live in `pc-bios/` and are still
  extracted. `configure:1734` references `roms/SLOF` only under `s390x-softmmu`.
- **`tests/lcitool/`** is the vendored `libvirt-ci` helper used by GitLab CI
  to build test container/VM images and is not read by meson/ninja.

**Verified end-to-end:** deleting `$HOME/qemu-11.0.3` and re-running
`bash qemu/scripts/build-qemu.sh` cleanly extracts 16,718 files, configures,
builds, and boots Android. Because an intermediate run that excluded only
`roms/` left a partial 12,240-file tree, the script explicitly checks `tar`'s
exit status and tells you to delete the partial tree before retrying.

## Measured times

Machine: Surface Pro 11, Snapdragon X, 10 logical cores (`nproc` = 10).

| Phase | With `roms/` + `tests/lcitool/` | With exclusions |
|---|---|---|
| Tarball extraction | fails (see above) | included below |
| Full script (extract + configure + ninja) from cached tarball | n/a | **3 min 42 s** (14:11:23 → 14:15:05) |
| `ninja -C build qemu-system-aarch64.exe -j 10` only | 112 s | 112 s and 105 s (two runs) |

Archive entries (`tar -tf qemu-11.0.3.tar.xz`): **84,758** total, including
**71,737** under `roms/` (84.6%) and **413** under `tests/lcitool/`. Extracted
tree with exclusions: **16,718** files, **0** under `roms/`.

Tarball size: 141,366,336 bytes. Executable: 115,879,936 bytes, PE
`coff-arm64` / `machine 0xaa64` (native ARM64, confirmed with `objdump -f`).

`ninja`: 2,072 total actions in the baseline builds (2,080 in the later
paired patched build).

## Equivalence check against the pacman binary

```
$ runtime/bin/habumi-qemu.exe --version | head -1
QEMU emulator version 11.0.3
```

Identical to `mingw-w64-clang-aarch64-qemu 11.0.3-1`.

```
$ runtime/bin/habumi-qemu.exe -display help
none gtk sdl egl-headless curses spice-app dbus
```

`sdl` present, `winq` absent — the expected baseline before adding the backend.

## Copying into `runtime/`

```
cp "$HOME/qemu-11.0.3/build/qemu-system-aarch64.exe" runtime/bin/habumi-qemu.exe
```

Dependency closure computed with the same BFS over `objdump -p` used by
`guest/scripts/assemble_runtime.py`: **103 DLLs** in the initial baseline
closure (later 104 with JACK, and **100** after adding `--disable-jack`).

**Note for downstream work:** `configure` picked up **pacman's virglrenderer
1.3.0** (`mingw-w64-clang-aarch64-virglrenderer`), not the project fork
`winq-emu-virglrenderer@alpha10`. When using `-display winq` and Venus,
`runtime/` must contain our `libvirglrenderer-1.dll`, otherwise Venus vanishes
silently (`assemble_runtime.py` copies the bridge *after* the dependency
closure to override it).

## Boot test

```
powershell -NoProfile -ExecutionPolicy Bypass -File "guest\scripts\start-android.ps1" -Eseguibile runtime/bin/habumi-qemu.exe
```

Result:

```
tentativo 1: QEMU pid 31632
  avvio sano: 1314 righe di seriale

AVVIO COMPLETATO. La finestra e' interattiva.
```

```
$ adb -s 127.0.0.1:5555 shell getprop sys.boot_completed
1
```

GPU chain and launcher confirmed:

```
ro.hardware.hwcomposer  = drm
GLES                    = Mesa, virgl (D3D12 (Qualcomm(R) Adreno(TM) X1-85 GPU)), OpenGL ES 3.1 Mesa 26.0.1
mCurrentFocus           = Window{... com.android.launcher3/...QuickstepLauncher}
```

**ADB pitfall:** after boot, `adb devices` lists **two** entries:

```
127.0.0.1:5555   device
emulator-5554    device
```

Commands without `-s` fail with `adb.exe: more than one device/emulator`.
Always pass `adb -s 127.0.0.1:5555 ...`.

## Idempotence

Re-running `bash qemu/scripts/build-qemu.sh`:
- skips downloading if `$HOME/qemu-11.0.3.tar.xz` already exists;
- skips extraction if `$HOME/qemu-11.0.3` already exists;
- skips `configure` if `build/build.ninja` already exists;
- `ninja` rebuilds only changed files.

## Files added for this gate

- `qemu/scripts/build-qemu.sh` (new)
- `qemu/QEMU-BUILD.md` (this file)
- `guest/scripts/start-android.ps1` (`-Eseguibile` parameter)
- `runtime/bin/habumi-qemu.exe` (build output, git-ignored)
