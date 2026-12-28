#!/bin/bash
# Recreates guest/images/android/data.img as an empty ext4 image.
#
# WHY IT EXISTS. Guest /data drifted out of sync with the system image: 66
# packages with wrong UIDs, and PackageManager reporting for each "I am not
# changing its files so it will probably fail". The symptom is a UI losing a
# different piece on every boot -- black notification shade once, iconless
# launcher another time -- ruining any visual verification. This happens when
# keeping /data across a system.img change.
#
# RUN INSIDE WSL, because the host lacks mkfs.ext4:
#   wsl -d Ubuntu-26.04 -- bash /mnt/c/.../guest/scripts/ricrea-data-img.sh
#
# The VM must be OFF: on Windows the file stays locked while QEMU is alive, and
# "tasklist | grep" is not a reliable check (I have seen it return zero with
# live processes). Better to verify by opening the file.
set -euo pipefail

# Derive the project root from THIS file's location: two levels above
# guest/scripts. Works in both MSYS and WSL because it uses the path the script
# was invoked with -- a hardcoded absolute path would only work on one machine.
RADICE="$(cd "$(dirname "$0")/../.." && pwd)"
IMG="$RADICE/guest/images/android/data.img"
DIM=4294967296   # 4 GiB, same as the previous image

if [ -e "$IMG" ]; then
    echo "esiste gia': $IMG"
    echo "spostalo o cancellalo prima, questo script non sovrascrive."
    exit 1
fi

echo "creo $IMG da $DIM byte"
truncate -s "$DIM" "$IMG"

# ^orphan_file and ^metadata_csum_seed: recent e2fsprogs enable them by
# default, but the guest kernel comes from Android 13 and may reject them at
# mount time. The initramfs does not format and HALTS if data.img cannot mount
# ("WINQ-FERMO: data.img non montabile"), so a rejected mount does not degrade:
# it blocks boot.
mkfs.ext4 -F -q -L data -O '^orphan_file,^metadata_csum_seed' "$IMG"

echo "fatto:"
ls -l "$IMG"
file "$IMG"
