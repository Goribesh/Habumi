#!/bin/bash
# aggiungi-chmod-snd.sh -- has init apply permissions on /dev/snd.
#
# WHY ueventd.rc IS NOT ENOUGH. The /dev/snd/* line was changed to 0666 in
# /system/etc/ueventd.rc (via rilassa-permessi-snd.sh) and the file in the image
# confirms it, yet the nodes stay crw------- (0600). ueventd is not broken: it
# applies the mode properly to everything else, verified on the same boot --
#
#     /dev/input/event0    crw-rw----  root input       (rule 0660)  OK
#     /dev/graphics/fb0    crw-rw----  root graphics    (rule 0660)  OK
#     /dev/tun             crw-rw----  system vpn       (rule 0660)  OK
#     /dev/snd/pcmC0D0p    crw-------  system audio     (rule 0666)  NO
#
# On /dev/snd it applies the OWNER (system audio, from the rule) but NOT the
# mode. The root cause was not found: ALSA core creates the nodes at 0600 (its
# devnode does not set *mode, so devtmpfs default applies) and no snd module
# parameter exposes a device_mode -- verified, /sys/module/snd/parameters only
# contains cards_limit, major, max_user_ctl_alloc_size, slots. This remains an
# open anomaly.
#
# Instead of fighting it we use init, which runs as root and whose chmod is
# unconditional. It costs two lines and does not depend on why ueventd behaves
# this way.
#
# WHAT IT IS FOR. qemu/probe/sonda-alsa-guest.c needs to ask the virtio-snd
# driver whether it grants an ALSA ring larger than 1024 frames (21.3 ms), which
# is the ceiling of the whole audio chain and therefore the only lever that
# increases headroom. Without access to /dev/snd the probe gets Permission
# denied.
#
# THIS WEAKENS THE IMAGE, and it must be stated: /dev/snd becomes openable by
# any process. It is a DIAGNOSTIC state, not for shipping. Revert with the
# backup:
#     cp guest/images/android/system.img.riserva-preueventd \
#        guest/images/android/system.img
#
# Run in WSL as root:
#   wsl.exe -u root bash /mnt/c/.../guest/scripts/aggiungi-chmod-snd.sh
set -euo pipefail

# Derive the project root from THIS file's location: two levels above
# guest/scripts. Works in both MSYS and WSL because it uses the path the script
# was invoked with -- a hardcoded absolute path would only work on one machine.
RADICE="$(cd "$(dirname "$0")/../.." && pwd)"
IMG="$RADICE/guest/images/android/system.img"
MNT=/mnt/sysimg
RC_REL=system/etc/init/winq-snd-diag.rc

echo "== 1. montaggio"
mkdir -p "$MNT"
mountpoint -q "$MNT" && umount "$MNT"
mount -o loop,rw "$IMG" "$MNT"

DIR="$MNT/system/etc/init"
[ -d "$DIR" ] || { echo "manca $DIR"; umount "$MNT"; exit 1; }

echo "== 2. spazio libero (il filesystem e' al 98,7%: un cp che lo esaurisce"
echo "      lascerebbe un file TRONCATO dentro l'immagine)"
df -h "$MNT" | tail -1

echo "== 3. il contesto SELinux da imitare, letto da un file gemello"
GEMELLO=$(ls "$DIR"/*.rc | head -1)
CTX=$(getfattr -n security.selinux --only-values "$GEMELLO" 2>/dev/null | tr -d '\0' || true)
echo "gemello: $(basename "$GEMELLO")   contesto: ${CTX:-(nessuno)}"
if [ -z "$CTX" ]; then
    echo "nessun contesto sul gemello: mi fermo invece di scrivere un file che"
    echo "Android potrebbe rifiutare senza nominare la causa."
    umount "$MNT"
    exit 1
fi

echo "== 4. scrivo la regola"
# "on property" instead of "on boot": /dev/snd nodes already exist at boot, but
# waiting for boot_completed decouples the action from device creation order,
# which is exactly what we did not figure out with ueventd.
cat > "$MNT/$RC_REL" <<'EOF'
# winq: opens /dev/snd to the diagnostic probe. DIAGNOSTIC STATE, not for
# shipping: see guest/scripts/aggiungi-chmod-snd.sh for why and how to revert.
on property:sys.boot_completed=1
    chmod 0666 /dev/snd/controlC0
    chmod 0666 /dev/snd/pcmC0D0p
    chmod 0666 /dev/snd/pcmC0D0c
    chmod 0666 /dev/snd/timer
EOF
chmod 644 "$MNT/$RC_REL"
chown 0:0 "$MNT/$RC_REL"
setfattr -n security.selinux -v "$CTX" "$MNT/$RC_REL"

echo "== 5. verifica di cio' che e' stato scritto"
ls -l "$MNT/$RC_REL"
echo "contesto: $(getfattr -n security.selinux --only-values "$MNT/$RC_REL" 2>/dev/null | tr -d '\0')"
echo "--- contenuto ---"
cat "$MNT/$RC_REL"

echo "== 6. smonto e controllo la coerenza"
sync
umount "$MNT"
e2fsck -fy "$IMG" || true

echo "== FATTO. Per tornare indietro:"
echo "   cp system.img.riserva-preueventd system.img"
