#!/bin/bash
# Installs kernel modules into the guest disk and copies it back to Windows.
#
# Run inside the WSL distro as root, after build-guest-kernel.sh.
#
# Needed because symbols left as modules by defconfig become unexplained
# runtime failures without installed modules. The case that prompted this
# script: CONFIG_BRIDGE remained a module, the module was absent, and Waydroid
# died on "ip link add type bridge: Unknown device type" after everything else
# -- including weston on DRM -- worked.
#
# Also applies the final Android properties so they do not need to be rewritten
# each session: inside the WSL distro they were gralloc=default and
# egl=swiftshader (CPU rendering) because there was no render node there.

set -euo pipefail

REALUSER="${SUDO_USER:-$(id -un)}"
SRCHOME=$(getent passwd "$REALUSER" | cut -d: -f6)
[ -d "$SRCHOME" ] || SRCHOME="$HOME"

KVER="${KERNEL_VERSION:-6.18.35}"
SRC="$SRCHOME/linux-$KVER"
IMG="${IMG:-$SRCHOME/guest-root.img}"
MNT="${MNT:-/mnt/guestroot}"
DEST="${DEST:-$(cd "$(dirname "$0")/../.." && pwd)/guest/images/guest-root.img}"

[ "$(id -u)" = 0 ] || { echo "serve root"; exit 1; }
[ -d "$SRC" ] || { echo "sorgenti del kernel assenti: $SRC"; exit 1; }
[ -f "$IMG" ] || { echo "immagine assente: $IMG"; exit 1; }

mkdir -p "$MNT"
mountpoint -q "$MNT" && umount "$MNT"
mount -o loop "$IMG" "$MNT"
trap 'umount "$MNT" 2>/dev/null || true' EXIT

echo "=== installazione dei moduli in $MNT"
make -C "$SRC" ARCH=arm64 INSTALL_MOD_PATH="$MNT" modules_install > /dev/null
KREL=$(cat "$SRC/include/config/kernel.release")
echo "    versione: $KREL"
echo "    moduli:   $(find "$MNT/lib/modules/$KREL" -name '*.ko*' | wc -l)"

echo "=== proprieta' Android per il percorso hardware"
PROP="$MNT/var/lib/waydroid/waydroid_base.prop"
if [ -f "$PROP" ]; then
    # Single line: backslash continuation inside single quotes is not expanded
    # by the shell, ends up inside the expression, and sed replies
    # "unterminated address regex".
    sed -i -e 's/^ro.hardware.gralloc=.*/ro.hardware.gralloc=gbm/' -e 's/^ro.hardware.egl=.*/ro.hardware.egl=mesa/' "$PROP"
    grep -E 'gralloc|egl' "$PROP" | sed 's/^/    /'
else
    echo "    ATTENZIONE: $PROP assente"
fi

sync
umount "$MNT"
trap - EXIT

echo "=== copia su Windows"
dd if="$IMG" of="$DEST" bs=16M status=none conv=fsync
ls -la "$DEST"
echo "=== fatto"
