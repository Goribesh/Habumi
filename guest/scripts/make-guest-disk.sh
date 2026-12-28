#!/bin/bash
# Builds the guest disk: a bootable ext4 image with the userspace needed to
# run Android.
#
# Run inside the WSL distro, as root, because it copies its own rootfs. That
# distro already has everything: systemd, waydroid 1.6.2, lxc 6.0.6, weston,
# and the Android images in /var/lib/waydroid/images. Rebuilding it from
# scratch inside a VM would redo work already done and verified in the
# previous session.
#
# The image is built **inside** the WSL filesystem and copied to Windows only
# at the end. Building directly on /mnt/c would be much slower: copying the
# rootfs involves hundreds of thousands of small files, each paying the 9p
# crossing. A single sequential copy at the end costs a fraction of that.

set -euo pipefail

SIZE="${SIZE:-24G}"
# When run as root, $HOME is /root, yet kernel sources and the image live in
# the real user's home: resolve it explicitly so this script works under both
# `wsl -u root` and sudo.
#
# Written flat on purpose. The compact form
#   SRCHOME="${SRCHOME:-$(getent passwd "${SUDO_USER:-x}" | cut -d: -f6)}"
# nests ${...} inside $(...) inside ${...}, and bash 5.3 misparses it: it
# closes the expansion at the first brace found later in the file, producing
# an error pointing to an unrelated line.
REALUSER="${SUDO_USER:-$(id -un)}"
if [ -z "${SRCHOME:-}" ]; then
    SRCHOME=$(getent passwd "$REALUSER" | cut -d: -f6)
fi
[ -d "$SRCHOME" ] || SRCHOME="$HOME"
IMG="${IMG:-$SRCHOME/guest-root.img}"
MNT="${MNT:-/mnt/guestroot}"
LABEL="guestroot"
DEST="${DEST:-$(cd "$(dirname "$0")/../.." && pwd)/guest/images/guest-root.img}"

[ "$(id -u)" = 0 ] || { echo "serve root"; exit 1; }

echo "=== immagine $IMG da $SIZE"
rm -f "$IMG"
fallocate -l "$SIZE" "$IMG"
mkfs.ext4 -q -F -L "$LABEL" "$IMG"

mkdir -p "$MNT"
mountpoint -q "$MNT" && umount "$MNT"
mount -o loop "$IMG" "$MNT"
trap 'umount "$MNT" 2>/dev/null || true' EXIT

echo "=== copia del rootfs (esclusi i filesystem virtuali)"
# --numeric-ids: do not go through the host user database.
# -H -A -X: hard links, ACLs, xattrs -- Android and lxc use them.
rsync -aHAX --numeric-ids --info=progress2 \
    --exclude='/dev/*' --exclude='/proc/*' --exclude='/sys/*' \
    --exclude='/run/*' --exclude='/tmp/*' --exclude='/mnt/*' \
    --exclude='/media/*' --exclude='/lost+found' \
    --exclude="$IMG" --exclude='/swapfile' \
    --exclude="$SRCHOME/linux-*" --exclude="$SRCHOME/*.tar.xz" \
    / "$MNT/"

echo
echo "=== adattamenti per il boot in QEMU"

# WSL does not use fstab; the guest does.
cat > "$MNT/etc/fstab" <<EOF
LABEL=$LABEL  /      ext4  defaults,noatime  0 1
tmpfs         /tmp   tmpfs defaults,nosuid   0 0
EOF

# Autologin on the serial console. Needed because the guest is driven by
# guest_console.py, which reads and writes that console: a password prompt
# would stall it on step one.
mkdir -p "$MNT/etc/systemd/system/serial-getty@ttyAMA0.service.d"
cat > "$MNT/etc/systemd/system/serial-getty@ttyAMA0.service.d/autologin.conf" <<'EOF'
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin root --noclear %I 115200 linux
EOF

# Networking: DHCP on any virtio interface. Without this the guest boots
# without network access, and apk/apt do not work.
mkdir -p "$MNT/etc/systemd/network"
cat > "$MNT/etc/systemd/network/20-virtio.network" <<'EOF'
[Match]
Name=en* eth*

[Network]
DHCP=yes
EOF
ln -sf /lib/systemd/system/systemd-networkd.service \
    "$MNT/etc/systemd/system/multi-user.target.wants/systemd-networkd.service" 2>/dev/null || true
ln -sf /lib/systemd/system/systemd-resolved.service \
    "$MNT/etc/systemd/system/multi-user.target.wants/systemd-resolved.service" 2>/dev/null || true

# WSL-specific files meaningless in the guest. /etc/resolv.conf in WSL is
# generated with the Windows host DNS: leaving it pointing there breaks name
# resolution.
rm -f "$MNT/etc/wsl.conf" "$MNT/init"
rm -f "$MNT/etc/resolv.conf"
ln -sf ../run/systemd/resolve/stub-resolv.conf "$MNT/etc/resolv.conf"

# The guest does not have /dev populated by WSL: devtmpfs handles it, but the
# mount directories must exist.
mkdir -p "$MNT/dev" "$MNT/proc" "$MNT/sys" "$MNT/run" "$MNT/tmp" "$MNT/mnt"
chmod 1777 "$MNT/tmp"

sync
df -h "$MNT" | tail -1
umount "$MNT"
trap - EXIT

echo "=== copia su Windows: $DEST"
mkdir -p "$(dirname "$DEST")"
# Large sequential copy: show progress because it takes minutes.
dd if="$IMG" of="$DEST" bs=16M status=progress conv=fsync

ls -la "$DEST"
echo "=== fatto"
