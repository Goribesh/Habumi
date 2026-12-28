#!/bin/bash
# Builds the initramfs that boots Android without containers.
#
# Must run in this machine's aarch64 WSL so busybox and the compositor are
# native aarch64 binaries.
#
# Produces guest/images/android/initramfs.img containing:
#   /init                          script that mounts overlays and execs second_stage
#   /bin/busybox                   static busybox, the script's only dependency
#   /winq/hwcomposer.drm.so        DRM compositor built for AOSP 13
#   /winq/vendor-props             lines appended to vendor/build.prop
#   /winq/HabumiClipboard.apk      clipboard app installed as a SYSTEM overlay
#   /winq/bootanimation.zip        boot animation overlaying /system/product/media
#
# system.img, vendor.img, and data.img stay untouched alongside it so official
# images remain unmodified and re-downloadable.

set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
IMG="$ROOT/guest/images/android"
OUTPUT="${WINQ_INITRAMFS_OUTPUT:-$IMG/initramfs.img}"
if [ -n "${WINQ_INITRAMFS_OUTPUT:-}" ] && [ -e "$OUTPUT" ]; then
    echo "STOP: isolated output already exists: $OUTPUT"
    exit 1
fi
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

if [ "$(uname -m)" != "aarch64" ]; then
    echo "STOP: host $(uname -m). initramfs must contain aarch64 binaries."
    exit 1
fi

BB="$(command -v busybox || true)"
if [ -z "$BB" ]; then
    echo "STOP: busybox missing. Install it with:"
    echo "    apt-get install -y busybox-static"
    exit 1
fi
# A dynamic busybox inside an initramfs without shared libraries fails with a
# kernel panic that does not name the cause.
if ! file "$BB" | grep -q 'statically linked'; then
    echo "STOP: $BB is not static. Install busybox-static."
    exit 1
fi

HWC="$ROOT/guest/images/vendor-overlay/hwcomposer.drm.so"
[ -f "$HWC" ] || { echo "STOP: missing $HWC"; exit 1; }

# Fail closed if the APK, boot animation, asound.conf, or 4096-frame audio HAL
# is missing, rather than producing an image that silently boots broken/muted.
APPUNTI="$ROOT/guest/appunti-guest/build/HabumiClipboard.apk"
[ -f "$APPUNTI" ] || { echo "STOP: missing $APPUNTI (build the guest app)"; exit 1; }
BOOTANIM="$ROOT/guest/bootanimation/bootanimation.zip"
[ -f "$BOOTANIM" ] || { echo "STOP: missing $BOOTANIM"; exit 1; }
ASOUND="$ROOT/guest/overlay-system/asound.conf"
[ -f "$ASOUND" ] || { echo "STOP: missing $ASOUND (guest would have no audio)"; exit 1; }

# 4096-frame ring audio HAL moved out of vendor.img on 2026-08-09 so vendor.img
# can remain unmodified. Without it, audio silently falls back to the 1024-frame
# ring and stutters under load.
HALAUDIO="$ROOT/guest/overlay-vendor/audio.primary.waydroid.so"
[ -f "$HALAUDIO" ] || { echo "STOP: missing $HALAUDIO (audio ring would silently revert to 1024 frames)"; exit 1; }

echo "=== assembling initramfs"
mkdir -p "$STAGE"/{bin,sbin,proc,sys,dev,tmp,android,winq,vendor_lower,vo,system_lower,so}
cp "$BB" "$STAGE/bin/busybox"
cp "$HERE/android-initramfs-init.sh" "$STAGE/init"
chmod +x "$STAGE/init" "$STAGE/bin/busybox"
cp "$HWC" "$STAGE/winq/hwcomposer.drm.so"
cp "$HALAUDIO" "$STAGE/winq/audio.primary.waydroid.so"
cp "$HERE/android-vendor.props" "$STAGE/winq/vendor-props"
# Waydroid vendor requires ro.vndk.lite=true (its HALs link libhidlbase and
# libbinder from /system); GSI rejects it via linkerconfig.
if [ "${WINQ_VNDK_LITE:-0}" = "1" ]; then
    echo "ro.vndk.lite=true" >> "$STAGE/winq/vendor-props"
    echo "    (ro.vndk.lite=true: for Waydroid vendor with its matching image)"
fi
cp "$APPUNTI" "$STAGE/winq/HabumiClipboard.apk"
cp "$BOOTANIM" "$STAGE/winq/bootanimation.zip"
cp "$ASOUND" "$STAGE/winq/asound.conf"
cp "$HERE/android-fstab" "$STAGE/winq/fstab.waydroid"
cp "$HERE/android-tablet.idc" "$STAGE/winq/QEMU_Virtio_Tablet.idc"
# Opt-in OMX probe requires an isolated output path.
if [ -n "${WINQ_OMX_NONBLOCKING_PROBE_LIB:-}" ]; then
    [ -n "${WINQ_INITRAMFS_OUTPUT:-}" ] || { echo "STOP: the OMX probe requires an isolated output path"; exit 1; }
    OMX_HASH=$(sha256sum "$WINQ_OMX_NONBLOCKING_PROBE_LIB")
    OMX_HASH=${OMX_HASH%% *}
    case "$OMX_HASH" in
        9bdf01dfd15160da62a0f7175219a84d197df25b72e8941b37b36b8b311b226c|\
        2402bdb295e97b48b493e4caa7891d4ff020a9eef01daa48a06cc4adf9ae81da) ;;
        *) echo "STOP: unverified OMX probe library"; exit 1 ;;
    esac
    cp "$WINQ_OMX_NONBLOCKING_PROBE_LIB" "$STAGE/winq/omx-nonblocking-probe.so"
    echo "    (experimental nonblocking OMX lookup probe included)"
fi
# Opt-in SystemUI probe requires an isolated output path.
if [ -n "${WINQ_SYSTEMUI_NULL_PROBE_APK:-}" ]; then
    [ -n "${WINQ_INITRAMFS_OUTPUT:-}" ] || { echo "STOP: the SystemUI probe requires an isolated output path"; exit 1; }
    SYSTEMUI_HASH=$(sha256sum "$WINQ_SYSTEMUI_NULL_PROBE_APK")
    SYSTEMUI_HASH=${SYSTEMUI_HASH%% *}
    [ "$SYSTEMUI_HASH" = "40f473924907f993d2eb73f81e6c31112eb06b411682edb0f319a6f21afcf888" ] || {
        echo "STOP: unverified SystemUI probe APK"; exit 1;
    }
    cp "$WINQ_SYSTEMUI_NULL_PROBE_APK" "$STAGE/winq/SystemUI.null-probe.apk"
    echo "    (experimental SystemUI null-list guard included)"
fi
# Live serial logcat is opt-in (floods serial; used while debugging boot).
if [ "${WINQ_LOGCAT:-0}" = "1" ]; then
    cp "$HERE/android-winq-logcat.rc" "$STAGE/winq/winq-logcat.rc"
    cp "$HERE/android-winq-logcat.sh" "$STAGE/winq/winq-logcat.sh"
    echo "    (live serial logcat included)"
fi
# Internal probe is opt-in (answers questions init logs do not, e.g. loaded hwcomposer).
if [ "${WINQ_PROBE:-0}" = "1" ]; then
    cp "$HERE/android-winq-probe.rc" "$STAGE/winq/winq-probe.rc"
    cp "$HERE/android-winq-probe.sh" "$STAGE/winq/winq-probe.sh"
    echo "    (internal probe included)"
fi

mkdir -p "$(dirname "$OUTPUT")"
( cd "$STAGE" && find . -print0 | cpio --null -o -H newc --quiet ) | gzip -9 > "$OUTPUT"

echo "=== result"
ls -l "$OUTPUT"
echo "contents:"
# Make "./" optional: newer cpio (Ubuntu 26.04) omits the prefix. With
# pipefail, an anchored empty grep would exit 1 AFTER writing a valid image.
zcat "$OUTPUT" | cpio -t --quiet 2>/dev/null | grep -E '^(\./)?(init|bin/busybox|winq/)' | sed 's/^/  /' || true
