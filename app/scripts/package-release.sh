#!/bin/bash
# app/scripts/package-release.sh -- packages the legacy distributable archive.
#
# Run in MSYS2 CLANGARM64 with an absolute path (same convention as
# build-shell.sh and test-shell.sh, since that shell starts in its home dir):
#   MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <project-root>/app/scripts/package-release.sh"
#
# Reads app/release/contenuto.txt (the measured list) and does not decide on
# its own what enters the archive. The shell and initramfs are rebuilt here so
# releases are reproducible rather than ad-hoc manual assemblies. Everything
# else (runtime/bin DLLs, QEMU data, images the project does not download) is
# copied from disk.
#
# Stops and names any missing file listed in contenuto.txt rather than silently
# producing an incomplete package.

set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"

# --- version: ONE single source of truth -------------------------------------
# 0.x rather than 1.0.0 is intentional while code signing, wider hardware
# coverage, and full copyright/source auditing remain open.
#
# Historical release notes preserved briefly:
# - 0.2.0 (2026-08-14): bundled Mesa 26.2.0 (runtime/bin/opengl32.dll),
#   virglrenderer context-loss fix (patch 0020), gl_flush_wait key, and removed
#   464 MB of stray development copies of habumi-qemu.exe from 0.1.0.
# - 0.2.1: translated the 16 visible shell UI strings to English (superseded
#   within two hours by 0.2.2; never published).
# - 0.2.2: replaced fixed 16 s serial-line count with progress-based watchdog
#   (8 s silence), degraded vCPU retries (6 -> 3 -> 1) on zero output, enabled
#   the variant button after boot failure, and corrected CPU docs (X Plus
#   X1P64100, 10-core).
# - 0.2.3 (issue #1): enabled Hyper-V synthetic features by default
#   (qemu-hv-sintetici; Surface Pro 12" X1P-42 boot dropped from 81-130 min to
#   ~2 min), retuned watchdog (60 s grace, 45 s silence, 300 s cap), added WHPX
#   diagnostics (qemu-diagnostica-whpx), and added the new boot animation.
# - 0.2.4: fixed orphan QEMU processes (job object), inherited clipboard socket
#   (non-inheritable handles; SO_REUSEADDR did NOT fix it), stale serial logs
#   held open by detached ADB server (mark serial/log handles non-inheritable),
#   and distinguished "alive and slow" from "stalled" at the 2-minute notice.
VERSIONE="$(tr -d '\r\n' < "$ROOT/app/release/version.txt")"
case "$VERSIONE" in
    0.3.*)
        echo "Use app/scripts/prepare-native-release.ps1 for the native Vulkan package."
        exit 1
        ;;
esac
NOME="Habumi"

CONTENUTO="$ROOT/app/release/contenuto.txt"
README_SRC="$ROOT/app/release/README.txt"
LICENSES_SRC="$ROOT/app/release/LICENSES"

[ -f "$CONTENUTO" ] || { echo "STOP: missing $CONTENUTO"; exit 1; }
[ -f "$README_SRC" ] || { echo "STOP: missing $README_SRC"; exit 1; }
[ -d "$LICENSES_SRC" ] || { echo "STOP: missing $LICENSES_SRC"; exit 1; }

# Output directory sits NEXT TO the project tree, not inside it, so a future
# run can never sweep a previous hundreds-of-MB archive into the next build.
DIST_DIR="$(cd "$ROOT/.." && pwd)/${NOME}-dist"
ARCHIVIO="$DIST_DIR/${NOME}-${VERSIONE}.zip"

echo "=== 1. building shell (Habumi.exe)"
bash "$ROOT/app/scripts/build-shell.sh"

echo "=== 2. building initramfs"
# build-android-initramfs.sh requires a real aarch64 host (checks uname -m).
# In MSYS2 CLANGARM64, uname -m still reports x86_64 because CLANGARM64 only
# describes the compiler toolchain, so we invoke the machine's aarch64 WSL.
WIN_ROOT="$(cygpath -w "$ROOT")"
WSL_DRIVE="$(printf '%s' "$WIN_ROOT" | cut -c1 | tr '[:upper:]' '[:lower:]')"
WSL_RESTO="$(printf '%s' "$WIN_ROOT" | cut -c3- | tr '\\' '/')"
WSL_ROOT="/mnt/${WSL_DRIVE}${WSL_RESTO}"
# MSYS_NO_PATHCONV prevents MSYS from rewriting "/mnt/c/..." into
# "C:/msys64/mnt/c/..."; wsl.exe needs the path interpreted inside WSL.
MSYS_NO_PATHCONV=1 wsl.exe -- bash "$WSL_ROOT/guest/scripts/build-android-initramfs.sh"

echo "=== 3. staging archive tree"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

N_ELENCO=0
while IFS= read -r riga || [ -n "$riga" ]; do
    # Strip trailing \r if local checkout converted line endings.
    riga="${riga%$'\r'}"
    if [ -z "$riga" ]; then
        continue
    fi
    if [ "${riga:0:1}" = "#" ]; then
        continue
    fi
    ORIGINE="$ROOT/$riga"
    if [ ! -f "$ORIGINE" ]; then
        echo "STOP: missing $ORIGINE (listed in contenuto.txt)"
        exit 1
    fi
    DEST="$STAGE/$riga"
    mkdir -p "$(dirname "$DEST")"
    cp "$ORIGINE" "$DEST"
    N_ELENCO=$((N_ELENCO + 1))
done < "$CONTENUTO"
echo "    $N_ELENCO files copied from contenuto.txt"

# README.txt and Start.cmd need CRLF in the distributed archive for Notepad /
# cmd.exe compatibility, even though .gitattributes keeps the repo LF.
# The first sed strips any existing CR (e.g. from core.autocrlf) so the second
# does not double it.
sed 's/\r$//' "$README_SRC" | sed 's/$/\r/' > "$STAGE/README.txt"
cp -r "$LICENSES_SRC" "$STAGE/LICENSES"
sed 's/\r$//' "$ROOT/app/release/Start.cmd" | sed 's/$/\r/' > "$STAGE/Start.cmd"

echo "=== 4. layout verification"
# The product computes its root two levels above runtime\bin\ and verifies it
# before starting. Catch layout mistakes here rather than after distribution.
if [ ! -f "$STAGE/runtime/bin/Habumi.exe" ]; then
    echo "STOP: staged tree is missing runtime/bin/Habumi.exe"
    exit 1
fi
if [ ! -d "$STAGE/guest/images" ]; then
    echo "STOP: staged tree is missing guest/images"
    exit 1
fi
if [ ! -f "$STAGE/Start.cmd" ]; then
    echo "STOP: staged tree is missing Start.cmd at root"
    exit 1
fi

echo "=== 4b. forbidden-string check"
# Optional because app/release/vietati.sh is private (it contains the forbidden
# strings themselves) and is not published in forks.
if [ -f "$ROOT/app/release/vietati.sh" ]; then
    . "$ROOT/app/release/vietati.sh"
    if ! controlla_vietati "$STAGE"; then
        echo "       Archive was NOT produced."
        exit 1
    fi
else
    echo "    (skipped: app/release/vietati.sh not present; normal in a fork)"
fi

N_TOTALE=$(find "$STAGE" -type f | wc -l)

echo "=== 5. archive"
mkdir -p "$DIST_DIR"
rm -f "$ARCHIVIO"
# Windows tar.exe (bsdtar) writes zip archives natively (already a runtime
# dependency). Listing top-level entries avoids prefixing every entry with "./".
VOCI=()
for voce in "$STAGE"/*; do
    VOCI+=("$(basename "$voce")")
done
( cd "$STAGE" && /c/Windows/System32/tar.exe --format zip -cf "$ARCHIVIO" "${VOCI[@]}" )

# Re-count entries directly from the archive (excluding directory entries) so
# a silently dropped file cannot go unreported.
N_ARCHIVIO=$(/c/Windows/System32/tar.exe -tf "$ARCHIVIO" | grep -vc '/$' || true)
if [ "$N_ARCHIVIO" != "$N_TOTALE" ]; then
    echo "STOP: staged $N_TOTALE files but archive contains $N_ARCHIVIO"
    exit 1
fi

echo "=== result"
echo "archive: $ARCHIVIO"
ls -l "$ARCHIVIO"
echo "files  : $N_ARCHIVIO (verified from archive)"
sha256sum "$ARCHIVIO"
