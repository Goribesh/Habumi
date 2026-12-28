#!/bin/sh
# Teaches virtio-gpu the formats Android uses for scanout.
#
# WHY THIS SCRIPT EXISTS instead of just the doc in guest/patches/.
# The change was applied manually to the kernel tree during phase 1, and
# guest/patches/kernel-virtio-gpu-formati-android.patch is its DOCUMENTATION,
# not an applicable patch ("patch: Only garbage was found in the patch input").
# Result: the working kernel existed as a binary and no one could rebuild it.
# Discovered while rebuilding the kernel to add policy routing: two builds in
# a row booted Android showing nothing, window stuck on "Display output is not
# active", caused by this missing change.
#
# THE DEFECT IT FIXES. The driver advertises only one primary-plane format,
# DRM_FORMAT_HOST_XRGB8888, and rejects everything else in
# virtio_gpu_user_framebuffer_create with ENOENT. Android composites in
# RGBX_8888 / RGBA_8888, which in DRM are XBGR8888 and ABGR8888: reversed
# channel order. SurfaceFlinger calls present ~30 times per second,
# drm_hwcomposer tries drmModeAddFB2, the kernel says no, and no framebuffer
# exists for scanout: the screen stays on the kernel console.
#
# ENOENT is misleading -- it sounds like a missing object, and led us to
# suspect invalid GEM handles, compositor cache, and DRM master permissions,
# all disproven by measurement.
#
# Why in the kernel instead of Android: SurfaceFlinger cannot be forced to BGRA
# (no public property), and swapping channels in the compositor would invert
# red and blue. The virtio-gpu protocol already knows the right formats
# (R8G8B8X8_UNORM = 134, R8G8B8A8_UNORM = 67): only the wiring is missing.
#
# IDEMPOTENT: re-running on an already-patched tree does nothing and exits 0.
set -eu

ALBERO="${1:-}"
if [ -z "$ALBERO" ] || [ ! -d "$ALBERO/drivers/gpu/drm/virtio" ]; then
    echo "uso: $0 <albero-del-kernel>"
    echo "     esempio: $0 \$HOME/linux-6.18.35"
    exit 1
fi

PLANE="$ALBERO/drivers/gpu/drm/virtio/virtgpu_plane.c"
DISPLAY="$ALBERO/drivers/gpu/drm/virtio/virtgpu_display.c"
for f in "$PLANE" "$DISPLAY"; do
    [ -f "$f" ] || { echo "FERMO: manca $f"; exit 1; }
done

fatto=0

# --- 1. the two formats in the primary plane list ---------------------------
if grep -q 'DRM_FORMAT_XBGR8888' "$PLANE"; then
    echo "  1/3 elenco dei formati: gia' presente"
else
    python3 - "$PLANE" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = "static const uint32_t virtio_gpu_formats[] = {\n\tDRM_FORMAT_HOST_XRGB8888,\n};"
b = ("static const uint32_t virtio_gpu_formats[] = {\n"
     "\tDRM_FORMAT_HOST_XRGB8888,\n"
     "\t/* winq: Android channel order (RGBX_8888 / RGBA_8888). */\n"
     "\tDRM_FORMAT_XBGR8888,\n"
     "\tDRM_FORMAT_ABGR8888,\n"
     "};")
if a not in t:
    sys.exit("elenco dei formati non nella forma attesa: albero diverso da 6.18?")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  1/3 elenco dei formati: aggiunti XBGR8888 e ABGR8888"
    fatto=1
fi

# --- 2. translation to host formats -----------------------------------------
if grep -q 'VIRTIO_GPU_FORMAT_R8G8B8X8_UNORM' "$PLANE"; then
    echo "  2/3 traduzione: gia' presente"
else
    python3 - "$PLANE" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = ("\tcase DRM_FORMAT_BGRA8888:\n"
     "\t\tformat = VIRTIO_GPU_FORMAT_A8R8G8B8_UNORM;\n"
     "\t\tbreak;\n")
b = a + ("\tcase DRM_FORMAT_XBGR8888:\n"
         "\t\tformat = VIRTIO_GPU_FORMAT_R8G8B8X8_UNORM;\n"
         "\t\tbreak;\n"
         "\tcase DRM_FORMAT_ABGR8888:\n"
         "\t\tformat = VIRTIO_GPU_FORMAT_R8G8B8A8_UNORM;\n"
         "\t\tbreak;\n")
if a not in t:
    sys.exit("il case di BGRA8888 non e' nella forma attesa")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  2/3 traduzione: aggiunti i due case"
    fatto=1
fi

# --- 3. check in fb_create --------------------------------------------------
if grep -q 'DRM_FORMAT_XBGR8888' "$DISPLAY"; then
    echo "  3/3 controllo in fb_create: gia' presente"
else
    python3 - "$DISPLAY" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = ("\tif (mode_cmd->pixel_format != DRM_FORMAT_HOST_XRGB8888 &&\n"
     "\t    mode_cmd->pixel_format != DRM_FORMAT_HOST_ARGB8888)\n")
b = ("\tif (mode_cmd->pixel_format != DRM_FORMAT_HOST_XRGB8888 &&\n"
     "\t    mode_cmd->pixel_format != DRM_FORMAT_HOST_ARGB8888 &&\n"
     "\t    mode_cmd->pixel_format != DRM_FORMAT_XBGR8888 &&\n"
     "\t    mode_cmd->pixel_format != DRM_FORMAT_ABGR8888)\n")
if a not in t:
    sys.exit("il controllo in fb_create non e' nella forma attesa")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  3/3 controllo in fb_create: esteso ai due formati"
    fatto=1
fi

# --- always verify: that is the point of this script ------------------------
echo "=== verifica"
mancanti=0
for coppia in \
    "$PLANE:DRM_FORMAT_XBGR8888" \
    "$PLANE:DRM_FORMAT_ABGR8888" \
    "$PLANE:VIRTIO_GPU_FORMAT_R8G8B8X8_UNORM" \
    "$PLANE:VIRTIO_GPU_FORMAT_R8G8B8A8_UNORM" \
    "$DISPLAY:DRM_FORMAT_XBGR8888" \
    "$DISPLAY:DRM_FORMAT_ABGR8888"; do
    f="${coppia%%:*}"
    s="${coppia##*:}"
    if grep -q "$s" "$f"; then
        printf "  %-34s %s\n" "$s" "in $(basename "$f")"
    else
        printf "  %-34s MANCANTE in %s\n" "$s" "$(basename "$f")"
        mancanti=1
    fi
done
[ "$mancanti" -eq 0 ] || { echo "FERMO: la modifica non e' completa."; exit 1; }
[ "$fatto" -eq 1 ] && echo "=== modifica applicata" || echo "=== nulla da fare, era gia' applicata"
exit 0
