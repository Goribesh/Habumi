#!/bin/bash
# Builds QEMU 11.0.3 in MSYS2 CLANGARM64, aarch64 target only.
#
# Why from source: the -display winq backend lives inside QEMU and cannot be
# added to a packaged binary. The version is pinned to match what we already
# use (mingw-w64-clang-aarch64-qemu 11.0.3-1) so our addition is the only
# variable, not a disguised version upgrade.
#
# Only aarch64-softmmu is built: other targets would triple build time with no
# benefit because this project only emulates aarch64.
set -euo pipefail
VER="${QEMU_VERSION:-11.0.3}"
SRC="$HOME/qemu-$VER"
JOBS="${JOBS:-$(nproc)}"

# The wrong toolchain compiles cleanly into a useless binary: MSVC on this
# machine has no ARM64 target here, and outside CLANGARM64 'clang' is either
# missing or targets another MSYS2 subsystem (MINGW64, UCRT64...) and emits
# x86_64 code.
if ! command -v clang >/dev/null 2>&1 || [ "$(clang -dumpmachine)" != "aarch64-w64-windows-gnu" ]; then
    echo "ERROR: MSYS2 CLANGARM64 environment required (clang -dumpmachine must" >&2
    echo "return aarch64-w64-windows-gnu). Launch with:" >&2
    echo "  MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc \"bash $0\"" >&2
    exit 1
fi

# 'diff' is not part of the CLANGARM64 toolchain: tests/qapi-schema/meson.build
# invokes it during 'configure' even when --target-list excludes tests and we
# only build qemu-system-aarch64.exe, because meson CONFIGURES all of tests/
# regardless of what ninja builds. Without 'diff', configure fails halfway with
# "ERROR: Program 'diff' not found or not executable". It lives in the MSYS
# 'diffutils' package (no mingw-w64-clang-aarch64- prefix).
if ! command -v diff >/dev/null 2>&1; then
    echo "ERROR: 'diff' is missing. Install with:" >&2
    echo "  pacman -S --needed diffutils" >&2
    exit 1
fi

if [ ! -d "$SRC" ]; then
    cd "$HOME"
    [ -f "qemu-$VER.tar.xz" ] || curl -fL -O "https://download.qemu.org/qemu-$VER.tar.xz"
    # REQUIRED, not just an optimization: a FULL extraction (without these
    # --exclude flags) FAILS on this machine with exit status 2 listing
    # uncreated symlinks under roms/ and tests/lcitool/. The archive has 72
    # symlinks (42 in roms/, 16 in tests/, 7 in subprojects/, 7 in rust/) that
    # all point to files that DO exist in the tarball. On MSYS2 without native
    # symlink privileges (no Developer Mode, non-admin), symlink creation falls
    # back to hard links, which require the target to already exist on disk at
    # extraction time -- an archive ordering issue, not missing content.
    # Excluding roms/ and tests/lcitool/ also saves ~85% of extracted files
    # (71,737 of 84,758).
    #
    # roms/ holds sources to REBUILD firmware (SeaBIOS, u-boot, edk2, skiboot...);
    # the prebuilt blobs QEMU uses at runtime live in pc-bios/ and are still
    # extracted. configure only mentions roms/SLOF under s390x-softmmu.
    #
    # tests/lcitool/ is the vendored libvirt-ci project used by GitLab CI to
    # prepare container/VM images and is not read when building the emulator.
    set +e
    tar -xf "qemu-$VER.tar.xz" \
        --exclude="qemu-$VER/roms/*" \
        --exclude="qemu-$VER/tests/lcitool/*"
    tar_status=$?
    set -e
    if [ "$tar_status" -ne 0 ]; then
        echo "ERROR: 'tar -xf' exited with status $tar_status. Likely additional" >&2
        echo "symlinks in the archive hit the same MSYS2 hard-link ordering" >&2
        echo "issue described above. Check the output above to see which folder" >&2
        echo "to add to --exclude. $SRC is incomplete: delete it manually before" >&2
        echo "retrying, or the next run will see it exists and skip extraction." >&2
        exit 1
    fi
fi

cd "$SRC"
if [ ! -f build/build.ninja ]; then
    # Options match what the project needs: virglrenderer for the bridge,
    # opengl for the GL path, sdl for A/B comparison with -display sdl.
    #
    # --disable-tests does NOT exist in QEMU 11.0.3 (neither in configure nor
    # meson_options.txt: "ERROR: unknown option --disable-tests"). It is also
    # unnecessary because we ask ninja only for qemu-system-aarch64.exe.
    #
    # --disable-guest-agent: qga requires windmc to compile its .mc resource
    # messages, and windmc does not exist in any MSYS2 repo (checked with
    # "pacman -F windmc" after "pacman -Fy"). We only build the emulator.
    #
    # --disable-jack: Habumi uses dsound only; disabling JACK removes libjack.dll
    # and its transitive AGPL-3.0-or-later dependency libdb-6.2.dll.
    #
    # --prefix=/clangarm64 --bindir=bin --with-suffix=qemu: WITHOUT THESE,
    # startup fails with "failed to find romfile \"efi-virtio.rom\"" even when
    # the file exists in runtime/share/qemu. At runtime QEMU computes the
    # relative path between CONFIG_BINDIR and CONFIG_QEMU_DATADIR from the
    # executable directory. configs/meson/windows.txt sets bindir='' and
    # qemu_suffix='' by default, which makes QEMU look in runtime/bin/share
    # instead of runtime/share. These flags restore the MSYS2 layout (bin/
    # beside share/qemu/). We never run "ninja install", so pacman is untouched.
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
fi
# Idempotent by design: if build/build.ninja already exists, configure is
# skipped and ninja rebuilds only changed files.
ninja -C build qemu-system-aarch64.exe -j "$JOBS"
ls -l build/qemu-system-aarch64.exe
./build/qemu-system-aarch64.exe --version | head -1
echo "=== QEMU-BUILT"
