#!/bin/busybox sh
# Initramfs PID 1: prepares partitions and hands control over to Android's
# **second-stage** init.
#
# Why it exists. Waydroid images have no boot path of their own: vendor
# contains no etc/fstab*, because they expect system and vendor to be mounted
# from outside, as the LXC container does. Android's first-stage init is
# precisely the code that requires that fstab, so it cannot be used. However,
# init selects its stage from its argument:
#
#     init                 -> FirstStageMain   (wants fstab; we do not have it)
#     init selinux_setup   -> loads policy
#     init second_stage    -> SecondStageMain  (expects everything pre-mounted)
#
# Verified with `strings` on the image binary: it knows all three.
# So we mount everything ourselves and invoke the third stage.
#
# vendor is exposed as an overlay instead of being modified: the image is 100%
# full, zero bytes free, and adding hwcomposer.drm.so would require enlarging
# and rewriting it every time a property changes. With overlayfs the image
# stays intact and modifications live in a tmpfs.

set -x
export PATH=/bin:/sbin

/bin/busybox --install -s /bin

mkdir -p /proc /sys /dev /tmp /android
mount -t proc     proc     /proc
mount -t sysfs    sysfs    /sys
mount -t devtmpfs devtmpfs /dev
mkdir -p /dev/pts
mount -t devpts devpts /dev/pts

# What FirstStageMain prepares and SecondStageMain takes for granted. Skipping
# the first stage skips this too, causing an abort that names only the symptom:
# without /dev/socket, StartPropertyService cannot listen and init kills itself
# with signal 6.
mkdir -p /dev/socket /dev/dm-user
chmod 0755 /dev/socket /dev/dm-user

# Binder devices. The kernel has CONFIG_ANDROID_BINDERFS=y, and with binderfs
# the driver no longer creates static misc devices: the three names listed in
# CONFIG_ANDROID_BINDER_DEVICES ("binder,hwbinder,vndbinder") appear only
# inside a mounted binderfs. Nobody mounts it: these images' init.rc does not
# do it because Waydroid created binders on the host and bind-mounted them
# into the container.
#
# Without these, servicemanager, hwservicemanager, and vold all abort with
# "Binder driver could not be opened", and the top-level symptom is simply a
# reboot with vold-failed.
mkdir -p /dev/binderfs
mount -t binder binder /dev/binderfs || { echo "WINQ-FERMO: binderfs non montabile" > /dev/kmsg; exec sh; }
# binderfs creates devices as 0600 root:root. servicemanager runs as user
# system and cannot open them: it aborts, nobody becomes context manager, and
# every process spins on "Not able to get context object on /dev/binder". In
# the normal boot path init.rc chmods them to 0666 right after mounting
# binderfs; here nobody mounts binderfs, so the chmod does not happen either.
chmod 0666 /dev/binderfs/binder /dev/binderfs/hwbinder /dev/binderfs/vndbinder
ln -sf /dev/binderfs/binder     /dev/binder
ln -sf /dev/binderfs/hwbinder   /dev/hwbinder
ln -sf /dev/binderfs/vndbinder  /dev/vndbinder
# One write per line: each write() to /dev/kmsg becomes a separate printk
# record, so redirecting ls output directly produces one character per line.
ls -l /dev/binderfs | while read -r l; do echo "=== winq: binderfs $l" > /dev/kmsg; done

# --- DRM nodes --------------------------------------------------------------
# devtmpfs creates them as 0600, and SurfaceFlinger runs as system: it cannot
# open them, Mesa finds no render node and falls back to llvmpipe. The symptom
# is threads llvmpipe-0..5 inside surfaceflinger, i.e. software rasterization
# while the GPU sits idle.
#
# /system/etc/ueventd.rc already has the right rule
#     /dev/dri/*   0666   root   graphics
# and the group does end up as graphics, but the mode stays 0600: ueventd finds
# the nodes already created here by devtmpfs and does not fix their mode.
# So we fix them where they are born.
if [ -d /dev/dri ]; then
    chmod 0666 /dev/dri/* 2>/dev/null
    ls -l /dev/dri | while read -r l; do echo "=== winq: dri $l" > /dev/kmsg; done
fi

# --- input nodes ------------------------------------------------------------
# Third time we hit the same pattern, after binderfs and /dev/dri: devtmpfs
# creates nodes as 0600, ueventd sees them already present and only updates the
# group. The right rule is already in /system/etc/ueventd.rc
#     /dev/input/*   0660   root   input
# yet the mode stays 0600, so EventHub opens nothing and InputReader reports
#     Input Reader State (Nums of device: 1)
#       Device -1: Virtual
# i.e. only the internal virtual keyboard: the window ignores mouse and
# keyboard, looking like a QEMU issue when it is actually permissions.
if [ -d /dev/input ]; then
    chmod 0660 /dev/input/* 2>/dev/null
    ls -l /dev/input | while read -r l; do echo "=== winq: input $l" > /dev/kmsg; done
fi

# --- dmabuf heaps -----------------------------------------------------------
# Fourth time the same pattern, and this is the one that makes the guest MUTE.
# devtmpfs creates /dev/dma_heap/system as 0600 system:system; ueventd sees it
# already exists and only fixes the group. /system/etc/ueventd.rc wants it as
#     /dev/dma_heap/system   0444   system   system
# but the mode stays 0600, and media.swcodec runs as user "mediacodec", not
# "system": it cannot open the heap, so Codec2 cannot allocate buffers.
#
# MEASURED, and the symptom is very far from the root cause:
#     E MediaCodec: Codec reported err 0xfffffff4/NO_MEMORY ... state 5/STARTING
#     E NuPlayerDecoder: Failed to start [c2.android.vorbis.decoder] decoder (err=-12)
# i.e. "out of memory" with 6 GB free. The decoder is CREATED and does not
# START, and what the user hears is silence: no ringtone, no notification, no
# audio playback. Anyone starting from audio checks the HAL, asound.conf, and
# the ALSA PCM -- which indeed stays "closed" -- and finds nothing, because the
# fault is in the permissions of a node unrelated to audio.
#
# Apply 0444, which is the mode written in the image: not a number we invented.
# The other heaps (default_cma_region, reserved) are not declared by ueventd,
# so they stay as they are.
if [ -d /dev/dma_heap ]; then
    chmod 0444 /dev/dma_heap/system* 2>/dev/null
    ls -l /dev/dma_heap | while read -r l; do echo "=== winq: dma_heap $l" > /dev/kmsg; done
fi

# --- SELinux ----------------------------------------------------------------
# Must be mounted here, while /sys is still in place: below we move /sys into
# the Android root, and from then on /sys/fs/selinux is no longer a valid
# mount point.
#
# With SELinux in the kernel, Android's proper chain is:
#     init selinux_setup   loads policy from /system/etc/selinux, sets
#                          permissive or enforcing per androidboot.selinux,
#                          then execs itself with "second_stage"
# Jumping straight to second_stage leaves the system without policy: it can
# suffice, since servicemanager just needs selinuxfs to exist, but it is not
# the intended path. `winq.selinux=skip` on the command line forces the
# shortcut to tell the two cases apart when something goes wrong.
STAGE=second_stage
if grep -qw 'winq.selinux=skip' /proc/cmdline 2>/dev/null; then
    echo "=== winq: selinux_setup saltato su richiesta" > /dev/kmsg
elif mount -t selinuxfs selinuxfs /sys/fs/selinux 2>/dev/null; then
    echo "=== winq: selinuxfs montato, passo per selinux_setup" > /dev/kmsg
    STAGE=selinux_setup
else
    echo "=== winq: nessun selinuxfs (kernel senza SELinux), vado diretto" > /dev/kmsg
fi

echo "=== winq: initramfs avviato" > /dev/kmsg

# --- Android root -----------------------------------------------------------
# system.img is system-as-root: it contains / directly, with /system inside.
mount -o ro /dev/vda /android || { echo "WINQ-FERMO: system.img non montabile" > /dev/kmsg; exec sh; }

# --- vendor as overlay ------------------------------------------------------
mkdir -p /vendor_lower /vo
mount -o ro /dev/vdb /vendor_lower || { echo "WINQ-FERMO: vendor.img non montabile" > /dev/kmsg; exec sh; }
# upperdir and workdir must reside on the same filesystem, and that filesystem
# must support xattrs: tmpfs does (CONFIG_TMPFS_XATTR in the guest kernel).
mount -t tmpfs -o mode=0755 tmpfs /vo
mkdir -p /vo/upper/lib64/hw /vo/work

# The DRM compositor, which is the reason for all of this.
cp /winq/hwcomposer.drm.so /vo/upper/lib64/hw/hwcomposer.drm.so
chmod 0644 /vo/upper/lib64/hw/hwcomposer.drm.so

# Audio HAL with a 4096-frame ring, in the SAME directory and via the same
# mechanism as the compositor above.
#
# It lived inside vendor.img until recently, and was the last image in the
# project that was not stock. Moving it here is what lets users download
# vendor.img from upstream instead of redistributing it: the file is 19 KB,
# the image is 241 MB.
#
# It is NOT a two-byte patch, even though installa-hal-4096.sh says so in its
# header comment: measured by extracting the .so from both images, 14,296 bytes
# differ across different sizes (19,880 vs 19,664). The .so is REBUILT, which
# is why it is shipped instead of patched at boot.
#
# It is TIED TO THE VENDOR BUILD it was derived from: if the upstream image is
# updated, this binary must be re-derived. Overlaying an HAL built for a
# different build breaks audio silently.
#
# If missing, we continue with the stock HAL instead of halting boot: the ring
# drops back to 1024 frames and stutter under load returns, but a guest with
# bad audio is better than a guest that does not boot. The initramfs builder
# stops earlier anyway, so reaching here without the file means someone
# assembled the initramfs by hand.
if [ -f /winq/audio.primary.waydroid.so ]; then
    cp /winq/audio.primary.waydroid.so /vo/upper/lib64/hw/audio.primary.waydroid.so
    chmod 0644 /vo/upper/lib64/hw/audio.primary.waydroid.so
else
    echo "=== winq: ATTENZIONE HAL audio assente: anello a 1024 frame, stutter atteso" > /dev/kmsg
fi

# Sets a property in a build.prop: REPLACES the line if it already exists,
# appends it only if it is truly missing.
#
# Needed because for ro.* properties the FIRST assignment wins, and the wrong
# approach is silent: appending "ro.product.locale=en-US" to a file that
# already contains "ro.product.locale=it-IT" makes a longer file and no change,
# with no error anywhere. The file changes; the property does not.
# The fixed lines from /winq/vendor-props stay appended because those
# properties do not exist in the image, so appending is correct.
imposta_prop() {
    prop_file=$1
    prop_chiave=$2
    prop_valore=$3
    # Escape dots in the key, otherwise regex treats them as "any character"
    # and matching the right line is only one possibility.
    prop_fuga=$(printf '%s' "$prop_chiave" | sed 's/\./\\./g')
    if grep -q "^$prop_fuga=" "$prop_file"; then
        sed -i "s|^$prop_fuga=.*|$prop_chiave=$prop_valore|" "$prop_file"
    else
        printf '%s=%s\n' "$prop_chiave" "$prop_valore" >> "$prop_file"
        echo "=== winq: $prop_chiave non c'era, aggiunta in coda" > /dev/kmsg
    fi
}

# build.prop: copy of the original plus our lines appended. For ro.* the FIRST
# assignment wins -- they are read-only and later attempts are rejected -- so
# appending works only for properties not already present above. Ours are not:
# verified, ro.hardware.hwcomposer is not set anywhere in the image.
cp /vendor_lower/build.prop /vo/upper/build.prop
cat /winq/vendor-props >> /vo/upper/build.prop

# Overrides taken from the kernel command line, in the form
#   winq.prop.ro.hardware.gralloc=minigbm_gbm_mesa
# Useful to test variants without rebuilding the initramfs: change one word in
# the scenario and reboot. They go **before** the fixed lines, because for ro.*
# the first assignment wins.
for arg in $(cat /proc/cmdline); do
    case "$arg" in
        winq.prop.*=*)
            coppia=${arg#winq.prop.}
            printf '%s\n' "$coppia" > /tmp/winq-override
            cat /vo/upper/build.prop >> /tmp/winq-override
            mv /tmp/winq-override /vo/upper/build.prop
            echo "=== winq: sovrascrittura da cmdline: $coppia" > /dev/kmsg
            ;;
    esac
done
chmod 0644 /vo/upper/build.prop

# Explicit check: which lines actually end up in vendor build.prop. Inferring
# property effects from Android behavior is slow and error-prone -- better to
# read the file init will actually read.
echo "=== winq: coda della build.prop del vendor" > /dev/kmsg
grep -E '^ro\.hardware|^ro\.vndk\.lite|^ro\.opengles' /vo/upper/build.prop > /dev/kmsg 2>&1

# --- product name: lives in odm, not system ---------------------------------
# The name Android displays does not come from /system/build.prop. init derives
# ro.product.model from per-partition variants following
# ro.product.property_source_order, and odm wins here. The log states it
# plainly:
#   init: Setting product property ro.product.model to 'WayDroid arm64 only
#         Device' (from ro.product.odm.model)
# At the Android root /odm is a symlink into vendor, and inside vendor.img
# /odm/etc is a real directory (inode 455): so the file to shadow is
# /vendor_lower/odm/etc/build.prop, and the existing vendor overlay is enough
# without touching the image.
#
# REPLACE, not append: the four ro.product.odm.* keys already exist in that
# file, and for ro.* the first assignment wins. Appending here would be a
# no-op pretending to do work.
if [ -f /vendor_lower/odm/etc/build.prop ]; then
    mkdir -p /vo/upper/odm/etc
    cp /vendor_lower/odm/etc/build.prop /vo/upper/odm/etc/build.prop
    imposta_prop /vo/upper/odm/etc/build.prop ro.product.odm.model        GodziDroid
    imposta_prop /vo/upper/odm/etc/build.prop ro.product.odm.name         GodziDroid
    imposta_prop /vo/upper/odm/etc/build.prop ro.product.odm.brand        GodziDroid
    imposta_prop /vo/upper/odm/etc/build.prop ro.product.odm.manufacturer GodziDroid
    chmod 0644 /vo/upper/odm/etc/build.prop
    echo "=== winq: nome del prodotto in odm/etc/build.prop" > /dev/kmsg
    grep -E '^ro\.product\.odm\.(model|name|brand|manufacturer)=' /vo/upper/odm/etc/build.prop > /dev/kmsg 2>&1
else
    # Non-fatal: the system still boots, with Waydroid's name. Still log it,
    # otherwise the old name would look like a sed that failed to match.
    echo "=== winq: ATTENZIONE nessun /odm/etc/build.prop nel vendor, nome non impostato" > /dev/kmsg
fi

# The fstab that vold expects. The overlay merges directories, so this file
# is added to /vendor/etc without hiding the rest.
# No touchscreen IDC for the tablet: declaring it a touchscreen turned it into
# a dead touch panel because QEMU never emits BTN_TOUCH on it. Left as a mouse,
# it provides a useful cursor; touch comes from the multitouch device, which
# Android recognizes automatically via ABS_MT axes.

# Tablet as pointer: without this Android treats it as a touchscreen because it
# advertises BTN_TOUCH, and waits for a contact that QEMU never sends.
mkdir -p /vo/upper/usr/idc
cp /winq/QEMU_Virtio_Tablet.idc /vo/upper/usr/idc/QEMU_Virtio_Tablet.idc
chmod 0644 /vo/upper/usr/idc/QEMU_Virtio_Tablet.idc

mkdir -p /vo/upper/etc
cp /winq/fstab.waydroid /vo/upper/etc/fstab.waydroid
chmod 0644 /vo/upper/etc/fstab.waydroid

# --- VINTF manifest without Waydroid HALs -----------------------------------
# The SurfaceFlinger in these images is patched by Waydroid: inside HidlComposer's
# constructor it waits for vendor.waydroid.display@1.0::IWaydroidDisplay, which
# is published by hwcomposer.waydroid.so -- the very compositor we are
# replacing. The backtrace shows it unambiguously:
#   getRawServiceInternal -> vendor.waydroid.display@1.0.so
#   -> Hwc2::HidlComposer::HidlComposer -> HWComposer -> SurfaceFlinger::init
# Result: init() never returns and SurfaceFlinger publishes nothing.
#
# getService waits because the interface is **declared** in the vendor
# manifest. Removing the declaration eliminates the wait: if the patched code
# handles a null pointer we continue, otherwise we get a clear crash instead
# of a silent hang. This is an experiment, not a final solution: the clean fix
# is a system.img whose SurfaceFlinger is not patched.
if [ -f /vendor_lower/etc/vintf/manifest.xml ] && ! grep -qw 'winq.keep_waydroid_hal' /proc/cmdline 2>/dev/null; then
    mkdir -p /vo/upper/etc/vintf
    # winq.no_mapper4 also strips graphics.mapper for a specific experiment:
    # drm_hwcomposer picks its BufferInfoGetter once -- BufferInfoMapperMetadata
    # if IMapper 4 exists, otherwise BufferInfoLibdrm -- and does not fall back
    # if conversion later fails. vendor has only one mapper 4.0, from
    # minigbm_gbm_mesa, which is a fork: if it does not expose standard plane
    # metadata you get "Failed to import buffer" forever. Making it unavailable
    # forces the legacy path, which matches gralloc.gbm.so (gbm_gralloc,
    # gralloc_handle_t handle).
    # ONLY vendor.waydroid.display, not all vendor.waydroid.*: also stripping
    # task and window prevents those services from registering --
    #   Service vendor.waydroid.task@1.0::IWaydroidTask/default must be in VINTF
    #   manifest in order to register/get
    # -- and task-hal-1-0 restarts every five seconds forever, holding back
    # the framework. Only display must be omitted, because that is what
    # SurfaceFlinger waits on.
    if grep -qw 'winq.no_mapper4' /proc/cmdline 2>/dev/null; then
        filtro='vendor\.waydroid\.display|graphics\.mapper'
    else
        filtro='vendor\.waydroid\.display'
    fi
    awk -v filtro="$filtro" '
        /<hal/          { buf = $0; dentro = 1; next }
        dentro          { buf = buf "\n" $0
                          if (/<\/hal>/) {
                              if (buf !~ filtro) print buf
                              dentro = 0
                          }
                          next }
                        { print }
    ' /vendor_lower/etc/vintf/manifest.xml > /vo/upper/etc/vintf/manifest.xml
    chmod 0644 /vo/upper/etc/vintf/manifest.xml
    prima=$(grep -c '<hal' /vendor_lower/etc/vintf/manifest.xml)
    dopo=$(grep -c '<hal' /vo/upper/etc/vintf/manifest.xml)
    echo "=== winq: manifest VINTF, blocchi hal $prima -> $dopo" > /dev/kmsg
fi

# Diagnostics: if present in the initramfs, install them. If absent, boot
# proceeds identically -- toggle on/off without touching anything else.
if [ -f /winq/winq-logcat.rc ]; then
    mkdir -p /vo/upper/etc/init
    cp /winq/winq-logcat.rc /vo/upper/etc/init/winq-logcat.rc
    cp /winq/winq-logcat.sh /vo/upper/etc/winq-logcat.sh
    chmod 0644 /vo/upper/etc/init/winq-logcat.rc
    chmod 0755 /vo/upper/etc/winq-logcat.sh
fi
if [ -f /winq/winq-probe.rc ]; then
    mkdir -p /vo/upper/etc/init
    cp /winq/winq-probe.rc /vo/upper/etc/init/winq-probe.rc
    cp /winq/winq-probe.sh /vo/upper/etc/winq-probe.sh
    chmod 0644 /vo/upper/etc/init/winq-probe.rc
    chmod 0755 /vo/upper/etc/winq-probe.sh
fi

mount -t overlay overlay \
    -o lowerdir=/vendor_lower,upperdir=/vo/upper,workdir=/vo/work \
    /android/vendor || { echo "WINQ-FERMO: overlay su /vendor fallito" > /dev/kmsg; exec sh; }

# --- system as a READ-ONLY overlay ------------------------------------------
# One mount for three customizations, because system.img stays untouched: it
# must remain the stock image the user downloads.
#
#   1. The clipboard APK as a SYSTEM app. `pm install` is not enough: a newly
#      installed app stays in "stopped" state until opened manually, and a
#      stopped app never receives BOOT_COMPLETED: measured, the process does
#      not even exist. Nor can you work around it from shell, since
#      BOOT_COMPLETED is protected and cannot be sent via `am broadcast`.
#      A system app is never stopped: the receiver fires at boot.
#   2. The boot animation. Goes in /system/product/media, NOT /system/media:
#      that directory does not exist in the image (verified), and writing to it
#      would create an overlay that shadows nothing and leaves the animation
#      unchanged.
#   3. Locale in /system/build.prop.
#
# READ-ONLY by construction: no upperdir, no workdir. overlayfs rejects all
# writes and no copy-up is possible, so /system stays immutable just as when
# mounted ro.
#
# In lowerdir the FIRST entry wins: /so/extra precedes /system_lower, so our
# files shadow same-named image files while everything else stays visible
# (directories merge).
#
# DEBT, not a design choice: files coming from tmpfs lack the SELinux labels
# they would have inside system.img (system_file for the APK, system_build_prop
# for build.prop). It only passes because SELinux runs permissive here. Under
# enforcing this block must be reworked (mount with -o context= or per-file
# labeling), otherwise zygote itself fails to read the APK.
mkdir -p /system_lower /so
# The bind gives the image contents a second, stable name. Needed because a
# few lines below the overlay mounts directly on /android/system: passing the
# same path as lowerdir is a circular reference, and after mounting that path
# shows the overlay instead of the image. With the bind the lower has its own
# name: copying build.prop below reads the original reliably, and we keep a
# way to compare image vs result.
mount --bind /android/system /system_lower || { echo "WINQ-FERMO: bind di /system fallito" > /dev/kmsg; exec sh; }
mount -t tmpfs -o mode=0755 tmpfs /so
mkdir -p /so/extra

# Place the probe ahead of the original system without rewriting the image.
# Pinned to the exact analyzed library: a different OTA must be rejected.
if [ -f /winq/omx-nonblocking-probe.so ]; then
    OMX_ORIGINAL=$(sha256sum /system_lower/lib64/android.hardware.media.omx@1.0.so)
    OMX_ORIGINAL=${OMX_ORIGINAL%% *}
    if [ "$OMX_ORIGINAL" != "b343ab767e7511b7c3abd522184ff1db8bb4b2d0c4491ed8ac63ff63509e8a50" ]; then
        echo "HABUMI-STOP: experimental OMX probe does not match this Android image" > /dev/kmsg
        exec sh
    fi
    mkdir -p /so/extra/lib64
    cp /winq/omx-nonblocking-probe.so /so/extra/lib64/android.hardware.media.omx@1.0.so
    chmod 0644 /so/extra/lib64/android.hardware.media.omx@1.0.so
    echo "=== Habumi: experimental nonblocking OMX lookup enabled" > /dev/kmsg
fi

# The rebuilt APK must match the exact analyzed SystemUI.
if [ -f /winq/SystemUI.null-probe.apk ]; then
    SYSTEMUI_ORIGINAL=$(sha256sum /system_lower/system_ext/priv-app/SystemUI/SystemUI.apk)
    SYSTEMUI_ORIGINAL=${SYSTEMUI_ORIGINAL%% *}
    SYSTEMUI_CANDIDATE=$(sha256sum /winq/SystemUI.null-probe.apk)
    SYSTEMUI_CANDIDATE=${SYSTEMUI_CANDIDATE%% *}
    if [ "$SYSTEMUI_CANDIDATE" != "40f473924907f993d2eb73f81e6c31112eb06b411682edb0f319a6f21afcf888" ]; then
        echo "HABUMI-STOP: experimental SystemUI probe hash mismatch" > /dev/kmsg
        exec sh
    fi
    case "$SYSTEMUI_ORIGINAL" in
        2f8fe1b0d88a33b26d3c7ea09dedf56248002ec00b86ba8431ed257573da6960)
            mkdir -p /so/extra/system_ext/priv-app/SystemUI
            cp /winq/SystemUI.null-probe.apk /so/extra/system_ext/priv-app/SystemUI/SystemUI.apk
            chmod 0644 /so/extra/system_ext/priv-app/SystemUI/SystemUI.apk
            echo "=== Habumi: experimental SystemUI null-list guard enabled" > /dev/kmsg
            ;;
        cfd004cabd71e43930b584faf2f754cbbee9c1febe5ea3e0a142e3400537ea26)
            echo "=== Habumi: keeping stock SystemUI for the verified Vanilla image" > /dev/kmsg
            ;;
        *)
            echo "HABUMI-STOP: experimental SystemUI probe does not match this Android image" > /dev/kmsg
            exec sh
            ;;
    esac
fi

if [ -f /winq/HabumiClipboard.apk ]; then
    mkdir -p /so/extra/app/HabumiClipboard
    cp /winq/HabumiClipboard.apk /so/extra/app/HabumiClipboard/HabumiClipboard.apk
    chmod 0755 /so/extra/app /so/extra/app/HabumiClipboard
    chmod 0644 /so/extra/app/HabumiClipboard/HabumiClipboard.apk
else
    echo "=== winq: ATTENZIONE APK degli appunti assente dall'initramfs" > /dev/kmsg
fi

if [ -f /winq/bootanimation.zip ]; then
    mkdir -p /so/extra/product/media
    cp /winq/bootanimation.zip /so/extra/product/media/bootanimation.zip
    chmod 0755 /so/extra/product /so/extra/product/media
    chmod 0644 /so/extra/product/media/bootanimation.zip
else
    echo "=== winq: ATTENZIONE bootanimation.zip assente dall'initramfs" > /dev/kmsg
fi

# asound.conf -- THIS IS WHAT MAKES AUDIO PLAY.
#
# WHY IT LIVES HERE AND NOT IN THE IMAGE. Previously this file was written
# directly into system.img by hand, which meant the image was no longer the one
# published by Waydroid. Going forward the images stay STOCK so users download
# them from upstream and we do not redistribute them: everything the project
# adds flows through this overlay.
#
# Without this file the HAL cannot find the ALSA device and the guest stays
# mute. The reason for the three aliased names, and the discarded attempt to
# pin period_size and buffer_size, are documented inside the file itself.
if [ -f /winq/asound.conf ]; then
    mkdir -p /so/extra/etc
    cp /winq/asound.conf /so/extra/etc/asound.conf
    chmod 0755 /so/extra/etc
    chmod 0644 /so/extra/etc/asound.conf
else
    echo "=== winq: ATTENZIONE asound.conf assente: il guest restera' muto" > /dev/kmsg
fi

# Locale. imposta_prop replaces the line if present and appends if missing:
# in the current image ro.product.locale already exists, so appending would do
# nothing (first assignment wins), yet we still cover the "missing" case
# because another image might omit it.
cp /system_lower/build.prop /so/extra/build.prop
imposta_prop /so/extra/build.prop ro.product.locale en-US
chmod 0644 /so/extra/build.prop
grep -E '^ro\.product\.locale=' /so/extra/build.prop > /dev/kmsg 2>&1

# Intentionally non-fatal: if the overlay fails to mount, Android still boots
# without the three customizations, and we can diagnose via adb. Stopping in an
# initramfs shell would take away the only useful channel.
if mount -t overlay overlay -o lowerdir=/so/extra:/system_lower /android/system; then
    echo "=== winq: overlay su /system montato (appunti, animazione, lingua)" > /dev/kmsg
    ls -l /android/system/app/HabumiClipboard /android/system/product/media/bootanimation.zip 2>&1 | while read -r l; do echo "=== winq: system $l" > /dev/kmsg; done
else
    echo "=== winq: ATTENZIONE overlay su /system fallito, avvio senza personalizzazioni" > /dev/kmsg
fi

# --- data -------------------------------------------------------------------
mount -o rw /dev/vdc /android/data || { echo "WINQ-FERMO: data.img non montabile" > /dev/kmsg; exec sh; }
mkdir -p /android/data/local/tmp
chmod 0771 /android/data

# First-stage init mounts these too: /mnt is a tmpfs with gid 1000 holding the
# two directories where vendor APEX partitions are later mounted. They must be
# created under the Android root, not the initramfs.
mount -t tmpfs -o mode=0755,uid=0,gid=1000 tmpfs /android/mnt
mkdir -p /android/mnt/vendor /android/mnt/product

# /linkerconfig must be a writable tmpfs. This is the linchpin holding the rest
# up: init runs `linkerconfig`, which writes ld.config.txt there -- the map
# telling the linker where APEX-provided libraries live. Without that file the
# linker cannot find anything under /apex, and every process depending on it
# dies:
#   linker: failed to find generated linker configuration from
#           "/linkerconfig/ld.config.txt"
#   CANNOT LINK EXECUTABLE "/system/bin/app_process64":
#           library "libnativeloader.so" not found
# That brought down zygote, netd, keystore2, audioserver, statsd, and
# gpuservice, each complaining about a different library -- six symptoms, one
# root cause.
mount -t tmpfs -o mode=0755,uid=0,gid=0 tmpfs /android/linkerconfig

# /metadata is a separate partition on real devices, and init writes to it
# during post-fs. A tmpfs is enough for a throwaway VM.
mkdir -p /android/metadata
mount -t tmpfs -o mode=0771,uid=0,gid=1000 tmpfs /android/metadata

echo "=== winq: partizioni pronte, passo a init second_stage" > /dev/kmsg

# Move the service mounts into the new root: switch_root does not carry them
# over, and second-stage init expects /proc, /sys, and /dev already mounted
# (normally mounted by first-stage init).
mount --move /proc /android/proc
mount --move /sys  /android/sys
mount --move /dev  /android/dev

exec switch_root /android /system/bin/init "$STAGE"
