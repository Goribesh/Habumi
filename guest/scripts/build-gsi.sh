#!/bin/bash
# Builds an Android 13 arm64 GSI from the already-synced AOSP tree.
#
# Why build instead of download: for Android 13 Google does not publish a
# direct GSI link, only the interactive browser-based Android Flash Tool. The
# AOSP 13 tree is already on disk on this machine -- it is what produced
# hwcomposer.drm.so -- so the GSI costs only CPU time and comes from the exact
# same revision, android-13.0.0_r84.
#
# Why it is needed. LineageOS for Waydroid's system.img has a patched
# SurfaceFlinger: it waits on vendor.waydroid.display@1.0::IWaydroidDisplay, a
# service published by hwcomposer.waydroid.so -- the very compositor we are
# replacing. Circular dependency. A GSI has a stock SurfaceFlinger.
#
# vendor is untouched: it provides vulkan.virtio.so, gralloc.minigbm_gbm_mesa,
# and libEGL_mesa.so, and declares ro.vndk.version=33, matching Android 13.
#
# Time: first full target build saturates all cores for 1.5 to 2 hours. The
# useful output is a single file, system.img.

set -euo pipefail

TREE="${AOSP_TREE:-$HOME/aosp-13}"
JOBS="${JOBS:-24}"
LUNCH="${LUNCH:-aosp_arm64-userdebug}"

[ -d "$TREE" ] || { echo "FERMO: albero assente in $TREE"; exit 1; }
cd "$TREE"

# The prehistoric clang used only for RenderScript bitcode links against
# libncurses.so.5, which modern distros no longer package: Ubuntu 26.04 only
# ships the wide variant, libncursesw.so.6. Without the symlink the build dies
# twenty minutes into analysis on the first RENDERSCRIPT_BITCODE target with
# fifteen identical errors:
#   clang.real: error while loading shared libraries: libncurses.so.5
# Check up front because the error arrives late and looks like an AOSP issue.
RS_CLANG="prebuilts/clang/host/linux-x86/clang-3289846/bin/clang.real"
if [ -x "$RS_CLANG" ] && ! "$RS_CLANG" --version >/dev/null 2>&1; then
    cat <<'EOF'
FERMO: il clang di RenderScript non parte, gli manca libncurses.so.5.

Da root, una volta per macchina:

    D=/lib/x86_64-linux-gnu
    ln -sf $D/libncursesw.so.6 $D/libncurses.so.5
    ln -sf $D/libtinfo.so.6    $D/libtinfo.so.5
    ldconfig

Le funzioni che quei binari usano sono identiche fra la 5 e la 6, quindi il
collegamento basta; non esiste un pacchetto libncurses5 su Ubuntu recente.
EOF
    exit 1
fi

echo "=== configurazione: $LUNCH"
# Keep set -u off from here: envsetup.sh and the functions it installs read
# unset variables and die with "TOP: unbound variable".
set +u
source build/envsetup.sh
lunch "$LUNCH"

echo "=== compilazione della GSI"
m -j"$JOBS"

echo "=== risultato"
OUT="$TREE/out/target/product/generic_arm64"
ls -l "$OUT/system.img"

# No conversion needed: contrary to what you might expect from a factory image,
# aosp_arm64's system.img is **already raw**. Running simg2img fails with
# "Failed to read sparse file" -- because it is not sparse.
#   file system.img -> Linux rev 1.0 ext2 filesystem data (extents) (large files)
# It mounts directly with mount -o loop and QEMU uses it as a disk as-is.
echo "=== tipo di immagine e impronta"
file "$OUT/system.img"
sha256sum "$OUT/system.img"

echo "=== GSI-PRONTA $OUT/system.img"
