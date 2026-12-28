#!/bin/bash
# qemu/scripts/apply-winq-patches.sh
# Copies our ui-winq sources into the QEMU tree and applies the patch series.
#
# We do not develop directly inside the QEMU tree: QEMU is downloaded and
# reproducible, whereas our sources live in this repo and are applied here
# (same discipline as research/patches/).
#
# The QEMU tree is extracted from a tarball, not a git repo: "git apply" works
# without a repository as long as paths match the current directory.
#
# -c core.autocrlf=false on every "git apply" below: on Windows systems where
# SYSTEM gitconfig sets core.autocrlf=true, git apply rewrites entire touched
# files with CRLF even outside a repo. Tarball files use LF, and corrupting
# line endings breaks subsequent patch checks. -c overrides per command only.
#
# MSYS2 CLANGARM64 does not ship "git" (only git-clang-format). Copy and patch
# run under any bash (including Git Bash); only the ninja compile re-enters
# MSYS2 CLANGARM64 explicitly.
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"

# Where the QEMU tree lives: Git Bash and MSYS2 have different $HOME folders
# (/c/Users/<user> vs /c/msys64/home/<user>). QEMU_SRC is an explicit override
# that fails closed if the requested directory does not exist.
UTENTE="$(id -un)"
if [ -n "${QEMU_SRC:-}" ]; then
    if [ ! -d "$QEMU_SRC" ]; then
        echo "STOP: QEMU_SRC points to $QEMU_SRC, which does not exist."
        echo "Unset QEMU_SRC to search the default locations."
        exit 1
    fi
    echo "=== QEMU tree: $QEMU_SRC (from QEMU_SRC)"
    SRC="$QEMU_SRC"
fi

CANDIDATI=("$HOME/qemu-11.0.3" "/c/msys64/home/$UTENTE/qemu-11.0.3")

SRC="${SRC:-}"
if [ -z "$SRC" ]; then
    for c in "${CANDIDATI[@]}"; do
        if [ -d "$c" ]; then
            SRC="$c"
            break
        fi
    done
    if [ -z "$SRC" ]; then
        echo "STOP: QEMU tree not found. Searched in order:"
        for c in "${CANDIDATI[@]}"; do
            echo "    $c"
        done
        echo "If it is elsewhere:  QEMU_SRC=<path> bash $0"
        exit 1
    fi
    echo "=== QEMU tree: $SRC"
fi

command -v git >/dev/null 2>&1 || { echo "STOP: git is required to apply patches (use Git Bash)"; exit 1; }

# Copy ALL winq* sources by glob rather than a hand-maintained list (a forgotten
# entry previously broke clean-tarball builds when winq-wheel.{c,h} were added).
# The glob naturally excludes test-winq-*.c and their test binaries.
COPIATI=0
for f in "$HERE"/ui-winq/winq*.c "$HERE"/ui-winq/winq*.h; do
    [ -e "$f" ] || continue
    cp "$f" "$SRC/ui/"
    COPIATI=$((COPIATI + 1))
done
echo "=== $COPIATI winq source files copied to ui/"
cp "$HERE/../app/shell/habumi-session.h" "$SRC/ui/"

# Check immediately that every winq-*.c referenced by ui/meson.build is present
# instead of waiting minutes for meson to report missing files one at a time.
ATTESI=$(grep -oE "winq-[a-z0-9-]+\.c" "$HERE/patches/qemu-aggiungi-winq.patch" | sort -u)
ASSENTI=""
for f in $ATTESI; do
    [ -f "$SRC/ui/$f" ] || ASSENTI="$ASSENTI $f"
done
if [ -n "$ASSENTI" ]; then
    echo "STOP: ui/meson.build requires files missing from $SRC/ui:$ASSENTI"
    echo "      Check qemu/ui-winq/ naming and the glob above."
    exit 1
fi

cd "$SRC"
GIT="git -c core.autocrlf=false"

# Marker-based check instead of "git apply --reverse --check": five patches
# touch the same hw/display/virtio-gpu-virgl.c, so neighboring context edits
# make already-applied patches look neither reversible nor applicable. Checking
# for a unique marker string introduced by each patch answers the right
# question ("is this change present in the tree?").
applicata() {   # $1 = marker, $2 = file relative to QEMU tree
    grep -qF "$1" "$SRC/$2"
}

innesta() {     # $1 = patch file, $2 = marker, $3 = file, $4 = label
    if applicata "$2" "$3"; then
        echo "=== $4: already applied"
        return 0
    fi
    if ! $GIT apply "$HERE/patches/$1"; then
        echo "STOP: $1 failed to apply and marker '$2' is missing in $3."
        echo "      The tree is partially patched. Start from a clean tarball."
        exit 1
    fi
    echo "=== $4: applied"
}

innesta qemu-aggiungi-winq.patch "{ 'name': 'winq' }" qapi/ui.json \
        "build patch"

# BEFORE diagnostica-gpu-tempo: introduces the WINQ_GPU_SENZA_BQL block that
# subsequent context expects. Also brings async fence callbacks
# (VIRGL_RENDERER_ASYNC_FENCE_CB, THREAD_SYNC, WINQ_FENCE_SINCRONE), worth
# 572 ms/s of main-loop time measured.
innesta qemu-diagnostica-virtio-snd.patch WINQ_FENCE_SINCRONE hw/display/virtio-gpu-virgl.c \
        "virtio-snd diagnostics and async fences"

innesta qemu-diagnostica-gpu-tempo.patch WINQ_CTX_FORCE0 hw/display/virtio-gpu-virgl.c \
        "GPU timing diagnostics"

# Functional fix (kept separate from diagnostic counters): calls
# virgl_renderer_force_ctx_0() selectively instead of unconditionally before
# every command, defaulting to calling it for safety.
innesta qemu-force-ctx0-selettivo.patch winq_ctx0_serve hw/display/virtio-gpu-virgl.c \
        "selective force_ctx_0 call"

# Must precede qemu-fasi-submit3d.patch (which touches getenv in winq_res_conta).
innesta qemu-diagnostica-risorse.patch WINQ_RES_MAX hw/display/virtio-gpu-virgl.c \
        "resource diagnostics"

# SUBMIT_3D phase timings and cached getenv flags. Depends on the two patches
# above; must follow them.
innesta qemu-fasi-submit3d.patch WINQ_FASE_CODA hw/display/virtio-gpu-virgl.c \
        "SUBMIT_3D phases"

# WINQ_SUBMIT_SENZA_CTX0 toggle (47 lines recovered from the original working
# tree during the 2026-08-13 linear regeneration).
innesta qemu-submit-senza-ctx0.patch WINQ_SUBMIT_SENZA_CTX0 hw/display/virtio-gpu-virgl.c \
        "WINQ_SUBMIT_SENZA_CTX0 toggle"

# WHPX loop diagnostics (issue #1): logs per-vCPU exits, hypervisor time, and
# hottest MMIO pages every 10 s. The next patch makes collection opt-in via
# WINQ_WHPX_STAT=1.
innesta qemu-diagnostica-whpx.patch winq_whpx_stat target/arm/whpx/whpx-all.c \
        "WHPX loop diagnostics"

innesta qemu-whpx-stat-opt-in.patch winq_whpx_opt_in target/arm/whpx/whpx-all.c \
        "opt-in WHPX diagnostics"

# Issue #1 fix: grant Hyper-V synthetic features to the partition by default.
# On Surface Pro 12" (X1P-42), this drops boot from 81-130 min to ~2 min.
# Set WINQ_HV_SINTETICI=0 at runtime to disable.
innesta qemu-hv-sintetici.patch winq_hv_sintetici target/arm/whpx/whpx-all.c \
        "Hyper-V synthetic features by default"

# Messages only: apply after the patches introducing these diagnostics.
innesta qemu-user-messages-english.patch "synthetic features granted to the partition" \
        target/arm/whpx/whpx-all.c "runtime messages in English"

# Pre-build gate: verify every expected marker before compiling so a forgotten
# patch can never silently produce a binary with missing behavior/diagnostics.
MANCANTI=""
QUANTI=0
verifica_marcatore() {   # $1 = marker, $2 = file, $3 = label
    QUANTI=$((QUANTI + 1))
    applicata "$1" "$2" || MANCANTI="$MANCANTI
    - $3 (marker '$1' missing in $2)"
}
verifica_marcatore "{ 'name': 'winq' }" qapi/ui.json                      "build patch"
verifica_marcatore WINQ_FENCE_SINCRONE hw/display/virtio-gpu-virgl.c      "virtio-snd and async fences"
verifica_marcatore WINQ_CTX_FORCE0     hw/display/virtio-gpu-virgl.c      "GPU timing diagnostics"
verifica_marcatore winq_ctx0_serve     hw/display/virtio-gpu-virgl.c      "selective force_ctx_0"
verifica_marcatore WINQ_RES_MAX        hw/display/virtio-gpu-virgl.c      "resource diagnostics"
verifica_marcatore WINQ_FASE_CODA      hw/display/virtio-gpu-virgl.c      "SUBMIT_3D phases"
verifica_marcatore WINQ_SUBMIT_SENZA_CTX0 hw/display/virtio-gpu-virgl.c   "WINQ_SUBMIT_SENZA_CTX0 toggle"
verifica_marcatore winq_whpx_stat      target/arm/whpx/whpx-all.c         "WHPX loop diagnostics"
verifica_marcatore winq_whpx_opt_in    target/arm/whpx/whpx-all.c         "opt-in WHPX diagnostics"
verifica_marcatore winq_hv_sintetici   target/arm/whpx/whpx-all.c         "Hyper-V synthetic features"
if [ -n "$MANCANTI" ]; then
    echo "STOP: tree is missing expected changes:$MANCANTI"
    echo "      Refusing to build an inconsistent binary."
    exit 1
fi
echo "=== $QUANTI of $QUANTI markers present"

# Linear regeneration (2026-08-13): all patches apply cleanly with strict
# "git apply" in the exact order above on a pristine 11.0.3 tarball. Order is
# mandatory because patches share context in hw/display/virtio-gpu-virgl.c.
# Note: qapi/ui.json in an old patched tree may have CRLF from before the
# core.autocrlf=false override.

# SOLO_INNESTO=1 stops here before compiling (useful for a freshly extracted
# tree that does not have build/build.ninja yet and needs configure first).
if [ -n "${SOLO_INNESTO:-}" ]; then
    echo "=== SOLO_INNESTO: stopping before compile"
    exit 0
fi

# ninja/clang for aarch64-w64-windows-gnu live inside MSYS2 CLANGARM64.
JOBS="${JOBS:-10}"
MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc \
    "cd '$SRC' && ninja -C build qemu-system-aarch64.exe -j $JOBS"
echo "=== WINQ-BUILT"
