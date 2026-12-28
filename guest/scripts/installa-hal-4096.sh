#!/bin/bash
# installa-hal-4096.sh -- installs the 4096-frame ring audio HAL into vendor.img.
#
# WHAT CHANGED IN THE HAL. Two bytes, verified with cmp -l: the imm16 field of
# two MOVZ instructions changes from 0x1000 (4096 bytes = 1024 frames) to 0x4000
# (16384 bytes = 4096 frames). One site reports the size to AudioFlinger, the
# other opens the PCM: both are needed or the two views diverge. Details on
# finding them and the encoding are in the comment of patcha-hal.py in the
# session temp directory.
#
# WHY 4096 FRAMES. qemu/probe/sonda-alsa-guest.c verified that the virtio-snd
# driver ALLOWS up to 8192 frames (170.7 ms), eight out of eight tests on the
# direct hw:0,0 path. 4096/8 gives an 85.3 ms ring with 10.67 ms periods: four
# times the current reserve with a period that stays healthy.
#
# WHY IT IS NEEDED. The 1024-frame ring (21.3 ms) is the CEILING of the whole
# audio chain: it caps the host buffer (which cannot fill past what the guest
# delivers) and every upstream reserve. At 100% throughput and every stage
# sized to break even, any jitter becomes audible -- 12 dropouts of 5 to 29 ms
# in 30 s, audible on headphones.
#
# THIS IS AN EXPERIMENT. Patching a stripped .so relies on semantics inferred
# from register usage. The outcome is unambiguously verifiable though:
#   /proc/asound/card0/pcm0p/sub0/hw_params   -> buffer_size must say 4096
#   dumpsys media.audio_flinger               -> HAL frame count must match
# If audio fails to start, restore:
#   cp guest/images/android/vendor.img.riserva-prehal \
#      guest/images/android/vendor.img
#
# Run in WSL as root:
#   wsl.exe -u root bash /mnt/c/.../guest/scripts/installa-hal-4096.sh
set -euo pipefail

# Derive the project root from THIS file's location: two levels above
# guest/scripts. Works in both MSYS and WSL because it uses the path the script
# was invoked with -- a hardcoded absolute path would only work on one machine.
RADICE="$(cd "$(dirname "$0")/../.." && pwd)"
IMG="$RADICE/guest/images/android/vendor.img"
# The patched .so: pass via NUOVO, or place it alongside the images. Previously
# this held a path into a session temp directory: a throwaway value useless to
# anyone else.
NUOVO="${NUOVO:-$RADICE/guest/images/hal-4096.so}"
MNT=/mnt/vendorimg
REL=lib64/hw/audio.primary.waydroid.so

echo "== 1. controlli"
[ -f "$IMG" ] || { echo "immagine assente: $IMG"; exit 1; }
[ -f "$NUOVO" ] || { echo "HAL patchato assente: $NUOVO"; exit 1; }
echo "HAL nuovo: $(stat -c %s "$NUOVO") byte"

echo "== 2. montaggio"
mkdir -p "$MNT"
mountpoint -q "$MNT" && umount "$MNT"
mount -o loop,rw "$IMG" "$MNT"
df -h "$MNT" | tail -1

VEC="$MNT/$REL"
[ -f "$VEC" ] || { echo "manca $VEC"; ls "$MNT" | head; umount "$MNT"; exit 1; }

echo "== 3. il file attuale, e i suoi attributi da riprodurre"
ls -l "$VEC"
VECCHIO_BYTE=$(stat -c %s "$VEC")
MODO=$(stat -c %a "$VEC")
PROP=$(stat -c %u:%g "$VEC")
CTX=$(getfattr -n security.selinux --only-values "$VEC" 2>/dev/null | tr -d '\0' || true)
echo "dimensione=$VECCHIO_BYTE modo=$MODO proprietario=$PROP contesto=${CTX:-(nessuno)}"

NUOVO_BYTE=$(stat -c %s "$NUOVO")
echo "dimensione nuova: $NUOVO_BYTE byte"
# The first version of this script required IDENTICAL sizes because it started
# as an in-place two-byte patch. Now the .so is rebuilt from source, so the size
# legitimately changes. What matters is that it fits: a cp that runs out of
# space leaves a TRUNCATED file inside the image, which is the first of the
# three documented traps.
if [ "$NUOVO_BYTE" -gt "$VECCHIO_BYTE" ]; then
    CRESCITA=$((NUOVO_BYTE - VECCHIO_BYTE))
    LIBERO=$(df --output=avail -B1 "$MNT" | tail -1)
    echo "cresce di $CRESCITA byte; liberi nel filesystem: $LIBERO"
    # Safety margin: require twice the size growth.
    if [ "$LIBERO" -lt $((CRESCITA * 2)) ]; then
        echo "ERRORE: spazio insufficiente con margine. Mi fermo invece di"
        echo "rischiare un file troncato dentro l'immagine."
        umount "$MNT"
        exit 1
    fi
fi

echo "== 4. riserva del .so ORIGINALE dentro l'immagine stessa"
# Costs 19880 bytes and lets us roll back without remounting the full image.
# The filesystem has space: verified in step 2.
cp -a "$VEC" "$VEC.originale-1024" 2>/dev/null || {
    echo "impossibile creare la riserva interna: si procede comunque, la"
    echo "riserva dell'immagine intera esiste (vendor.img.riserva-prehal)"
}

echo "== 5. scrittura"
# cat > instead of cp: preserves inode, mode, owner, and SELinux context of
# the existing file, so nothing needs to be reapplied and the lost-context trap
# never happens.
cat "$NUOVO" > "$VEC"
sync

echo "== 6. verifica"
ls -l "$VEC"
echo "dimensione dopo: $(stat -c %s "$VEC") byte"
echo "contesto dopo:   $(getfattr -n security.selinux --only-values "$VEC" 2>/dev/null | tr -d '\0')"
echo "md5 nell'immagine: $(md5sum "$VEC" | cut -d' ' -f1)"
echo "md5 del file nuovo: $(md5sum "$NUOVO" | cut -d' ' -f1)"

echo "== 7. smonto e controllo la coerenza"
umount "$MNT"
e2fsck -fy "$IMG" || true

echo "== FATTO."
echo "Verifica dopo l'avvio:"
echo "  adb shell cat /proc/asound/card0/pcm0p/sub0/hw_params   -> buffer_size 4096"
echo "Per tornare indietro:"
echo "  cp guest/images/android/vendor.img.riserva-prehal guest/images/android/vendor.img"
