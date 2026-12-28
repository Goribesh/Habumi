#!/bin/bash
# rilassa-permessi-snd.sh -- widens /dev/snd/* from 0660 to 0666 in system.img.
#
# WHY. qemu/probe/sonda-alsa-guest.c needs to ask the virtio-snd driver
# whether it grants an ALSA ring larger than 1024 frames (21.3 ms), which is
# the ceiling of the whole audio chain. Yet /dev/snd/pcmC0D0p is crw-------
# system audio, the shell user is not in the audio group, and Waydroid has
# neither "adb root" nor "su": the probe gets Permission denied on 16 of 16
# tests. The rule lives in /system/etc/ueventd.rc inside system.img.
#
# Run in WSL as root:
#   wsl.exe -u root bash <root>/guest/scripts/rilassa-permessi-snd.sh
#
# THREE TRAPS, all already paid for in this project:
#
#  1. A full filesystem makes cp leave a TRUNCATED file inside the image.
#     Does NOT apply here: 0660 and 0666 are the same length, so the file does
#     not grow by a single byte. Still checked before and after.
#  2. The SELinux context must be reproduced: without it Android rejects the
#     file and the symptom does not name the cause. Read before, reapplied
#     after.
#  3. Nested PowerShell -> wsl -> bash quoting eats variables: that is why this
#     script exists instead of a one-liner.
#
# REVERSIBLE: the backup sits in system.img.riserva-preueventd, verified by MD5
# before this edit.
set -euo pipefail

# Derive the project root from THIS file's location: two levels above
# guest/scripts. Works in both MSYS and WSL because it uses the path the script
# was invoked with -- a hardcoded absolute path would only work on one machine.
RADICE="$(cd "$(dirname "$0")/../.." && pwd)"
IMG="$RADICE/guest/images/android/system.img"
MNT=/mnt/sysimg

echo "== 1. controlli preliminari"
[ -f "$IMG" ] || { echo "immagine assente: $IMG"; exit 1; }
ls -l "$IMG"
command -v e2fsck >/dev/null || { echo "e2fsck assente: apt install e2fsprogs"; exit 1; }
command -v getfattr >/dev/null || { echo "getfattr assente: apt install attr"; exit 1; }

echo "== 2. montaggio in lettura/scrittura"
mkdir -p "$MNT"
mountpoint -q "$MNT" && umount "$MNT"
mount -o loop,rw "$IMG" "$MNT"
mount | grep -F "$MNT"

# The file may live under etc/ (image mounted at /system) or system/etc/
# (system-as-root image). Do not guess: search.
echo "== 3. trovo ueventd.rc"
RC=""
for c in "$MNT/etc/ueventd.rc" "$MNT/system/etc/ueventd.rc"; do
    if [ -f "$c" ]; then RC="$c"; break; fi
done
if [ -z "$RC" ]; then
    echo "ueventd.rc non trovato. Contenuto della radice dell'immagine:"
    ls "$MNT" | head -20
    umount "$MNT"
    exit 1
fi
echo "trovato: $RC"
PRIMA_BYTE=$(stat -c %s "$RC")
echo "dimensione prima: $PRIMA_BYTE byte"

echo "== 4. la riga da cambiare, come e' adesso"
grep -n "/dev/snd" "$RC" || { echo "nessuna riga /dev/snd"; umount "$MNT"; exit 1; }

echo "== 5. il contesto SELinux, da riprodurre dopo (trappola 2)"
CTX=$(getfattr -n security.selinux --only-values "$RC" 2>/dev/null | tr -d '\0' || true)
echo "contesto: ${CTX:-(nessuno)}"

echo "== 6. la modifica: 0660 -> 0666 sulla sola riga /dev/snd"
# Run sed ONLY on the line containing /dev/snd: replacing 0660 globally would
# change permissions of unrelated devices.
sed -i '\#/dev/snd#s/0660/0666/' "$RC"
grep -n "/dev/snd" "$RC"

DOPO_BYTE=$(stat -c %s "$RC")
echo "dimensione dopo: $DOPO_BYTE byte"
if [ "$PRIMA_BYTE" != "$DOPO_BYTE" ]; then
    echo "ERRORE: la dimensione e' cambiata ($PRIMA_BYTE -> $DOPO_BYTE)."
    echo "Non era previsto: 0660 e 0666 hanno la stessa lunghezza. Mi fermo,"
    echo "e la riserva system.img.riserva-preueventd va ripristinata."
    umount "$MNT"
    exit 1
fi

echo "== 7. riapplico il contesto SELinux"
if [ -n "$CTX" ]; then
    setfattr -n security.selinux -v "$CTX" "$RC"
    echo "riapplicato: $(getfattr -n security.selinux --only-values "$RC" 2>/dev/null | tr -d '\0')"
else
    echo "nessun contesto da riapplicare (l'originale non ne aveva)"
fi

echo "== 8. smonto e verifico la coerenza del filesystem"
sync
umount "$MNT"
# -fy: force check and answer yes. An inconsistent image shipped to the guest
# yields symptoms that do not name the cause.
e2fsck -fy "$IMG" || true

echo "== FATTO. Per tornare indietro:"
echo "   cp system.img.riserva-preueventd system.img"
