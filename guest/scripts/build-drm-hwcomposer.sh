#!/bin/bash
# Builds hwcomposer.drm.so for Android 13 arm64.
#
# **Must run on an x86_64 Linux machine**, not this PC. The android-13 manifest
# only has prebuilts/clang/host/darwin-x86 and linux-x86, with zero arm64 host
# references: AOSP 13 builds only on x86_64 hosts, and WSL on this machine is
# arm64 so it cannot run those binaries.
#
# What it produces and why it is needed. Our Android image has the right
# rendering path -- vulkan.virtio.so (Venus), libEGL_mesa.so, gralloc.gbm.so --
# but its only hardware compositor is hwcomposer.waydroid.so, which sends
# frames to a Wayland server. The Windows app instead needs Android to scan out
# to /dev/dri/card0: the guest kernel issues SET_SCANOUT over virtio-gpu, the
# bridge receives the texture, and the window presents it.
#
# vendor declares android.hardware.graphics.composer@2.1::IComposer as
# passthrough, so the generic service loads
# hwcomposer.<ro.hardware.hwcomposer>.so: swapping the compositor is built into
# the mechanism -- just add the .so and change that property.
#
# Disk and time, measured on an android-13 tree with --depth=1:
#   ~100 GB disk, hours to sync on gigabit, then the first build saturates all
#   cores for about an hour. With 32 cores and 32 GB RAM keep -j24: soong is
#   memory-hungry and risks OOM at -j32.

set -euo pipefail

TAG="${AOSP_TAG:-android-13.0.0_r84}"
TREE="${AOSP_TREE:-$HOME/aosp-13}"
JOBS="${JOBS:-24}"
# Kept separate from JOBS on purpose: see the 429 comment below.
SYNC_JOBS="${SYNC_JOBS:-8}"
# The Cuttlefish target is a full device, so the config includes vendor.
# A GSI target like aosp_arm64 builds only system and can exclude vendor
# modules.
LUNCH="${LUNCH:-aosp_cf_arm64_only_phone-userdebug}"

if [ "$(uname -m)" != "x86_64" ]; then
    echo "FERMO: host $(uname -m). AOSP 13 richiede un host x86_64."
    exit 1
fi

# --- WSL2: two traps that cost hours ----------------------------------------
if grep -qi microsoft /proc/version 2>/dev/null; then
    echo "=== rilevato WSL2"

    # 1. The tree cannot live on /mnt/c. Windows' filesystem is not
    #    case-sensitive, and AOSP contains files differing only by case: sync
    #    appears to succeed and the build fails later with cryptic errors.
    #    Every access also crosses 9p, which is very slow on millions of small
    #    files.
    case "$TREE" in
        /mnt/*)
            echo "FERMO: \$AOSP_TREE e' su $TREE, cioe' un disco Windows."
            echo "       AOSP va costruito nel filesystem della WSL, per esempio"
            echo "       ~/aosp-13. Il filesystem di Windows non e' case sensitive"
            echo "       e AOSP contiene file che differiscono solo per il maiuscolo."
            exit 1
            ;;
    esac

    # 2. By default WSL2 gives the VM half of host RAM. On 32 GB that is 16 GB,
    #    and soong with -j24 wants more: the OOM killer strikes deep into the
    #    build.
    mem_gb=$(awk '/MemTotal/{printf "%d", $2/1048576}' /proc/meminfo)
    echo "    RAM disponibile alla WSL: ${mem_gb} GB"
    if [ "$mem_gb" -lt 20 ]; then
        cat <<'EOF'
    ATTENZIONE: meno di 20 GB visibili. Conviene alzare il limite creando
    C:\Users\<utente>\.wslconfig con:

        [wsl2]
        memory=24GB
        swap=16GB
        processors=24

    poi `wsl --shutdown` e riapri la shell. Senza questo, soong con -j24 puo'
    finire ucciso dall'OOM killer dopo mezz'ora di compilazione.
EOF
    fi
fi

# Check disk space up front, not mid-sync: the tree plus out/ reach roughly
# 250 GB, and in WSL2 they grow inside the vhdx, consuming Windows disk space.
avail_gb=$(df -BG --output=avail "$(dirname "$TREE")" 2>/dev/null | tail -1 | tr -dc '0-9')
echo "=== spazio disponibile: ${avail_gb:-?} GB (servono ~250)"
if [ -n "$avail_gb" ] && [ "$avail_gb" -lt 250 ]; then
    echo "FERMO: spazio insufficiente. L'albero con --depth=1 sono ~100 GB,"
    echo "       la directory out un'altra centinaia e mezza."
    exit 1
fi

echo "=== prerequisiti"
missing=""
for b in git python3 repo curl unzip zip rsync bison flex bc; do
    command -v "$b" >/dev/null || missing="$missing $b"
done
if [ -n "$missing" ]; then
    cat <<EOF
FERMO: mancano:$missing

Su Debian/Ubuntu:
    sudo apt install -y git-core gnupg flex bison build-essential zip curl \\
        zlib1g-dev libc6-dev-i386 x11proto-core-dev libx11-dev lib32z1-dev \\
        libgl1-mesa-dev libxml2-utils xsltproc unzip fontconfig rsync bc \\
        python3 openjdk-17-jdk

E per repo:
    mkdir -p ~/bin && curl -o ~/bin/repo https://storage.googleapis.com/git-repo-downloads/repo
    chmod +x ~/bin/repo && export PATH=~/bin:\$PATH
EOF
    exit 1
fi

echo "=== albero $TAG in $TREE"
mkdir -p "$TREE"
cd "$TREE"
if [ ! -d .repo ]; then
    # --depth=1 and --no-tags: we need content, not history. That is the
    # difference between ~100 GB and several hundred.
    #
    # NO --partial-clone with --clone-filter=blob:limit=10M (tried and dropped):
    # that filter defers blobs >10 MB to checkout, and checkout fetches them
    # from the server one by one, serially. On the four repos with the largest
    # blobs -- external/tensorflow, prebuilts/clang/host/linux-x86,
    # prebuilts/module_sdk/art, external/fonttools -- sync died every time on
    #   platform/external/tensorflow checkout c8c3848d...
    # Saving fetch bandwidth only to lose checkout is a bad trade: bandwidth is
    # not the bottleneck here, server rate limiting is.
    repo init -u https://android.googlesource.com/platform/manifest \
        -b "$TAG" --depth=1 --no-tags
fi

# Repair a tree previously initialized with the blob filter. The filter does
# NOT live in individual project-objects: repo stores it in manifests.git and
# passes it to project fetches, so it must be unset there. (Searching
# project-objects is pointless: verified, zero occurrences.)
if [ -d .repo/manifests.git ]; then
    for k in repo.partialclone repo.clonefilter remote.origin.partialclonefilter; do
        git --git-dir=.repo/manifests.git config --unset-all "$k" 2>/dev/null || true
    done
    echo "=== filtro sui blob disattivato per i fetch successivi"
fi
# NO --fail-fast: sync pulls thousands of repositories for hours, and an
# occasional hiccup is normal. With --fail-fast that single hiccup throws away
# all work done so far -- exactly how the first attempt died, without even
# leaving the error in the log.
# --force-sync repairs trees left half-synced by a previous attempt.
# Sync parallelism is not build parallelism, and confusing them costs hours.
# At -j24 Google's git servers return
#   error: RPC failed; HTTP 429
# i.e. they rate-limit requests, and sync fails in bursts leaving half-baked
# work trees ("Cannot initialize work tree"). Eight is the practical threshold.
# --force-sync repairs the ones left broken by previous runs.
#
# NO --optimized-fetch -- the most expensive lesson of this build. That flag
# skips fetching a project whose revision appears to already be present. After
# 429 truncated four fetches -- external/tensorflow, external/fonttools,
# prebuilts/clang/host/linux-x86, prebuilts/module_sdk/art -- the ref existed
# but the objects did not: every later retry skipped them and died on checkout
# in thirty seconds without downloading anything. The retry loop spun uselessly
# because the optimization prevented it from repairing.
tries=0
until repo sync -c -j"$SYNC_JOBS" --no-tags --force-sync; do
    tries=$((tries + 1))
    if [ "$tries" -ge 8 ]; then
        echo "FERMO: repo sync fallito $tries volte di seguito."
        exit 1
    fi
    echo "=== sync interrotto, tentativo $((tries + 1)) di 8 fra 30 secondi"
    sleep 30
done

echo "=== configurazione: $LUNCH"
# Keep set -u off from here to the end, and do not turn it back on. envsetup.sh
# and the functions it installs -- lunch, m, gettop -- read unset variables,
# and with set -u enabled the first read kills them:
#   build/envsetup.sh: line 935: TOP: unbound variable
#   Couldn't locate the top of the tree. Try setting TOP.
# The message is misleading: TOP does not need to be set, set -u is the issue.
# Those functions read several others too, so exporting TOP manually would just
# shift the error to the next one.
set +u
source build/envsetup.sh
lunch "$LUNCH"

# Only the module we need. Running bare `m` would build the entire image,
# which we do not want here: the deliverable is a single .so to inject into an
# existing vendor.
echo "=== compilazione di hwcomposer.drm"
m -j"$JOBS" hwcomposer.drm

echo "=== risultato"
find out/target/product -name 'hwcomposer.drm.so' -printf '%p  %s byte\n'

cat <<'EOF'

=== cosa portare indietro

Il file hwcomposer.drm.so trovato qui sopra. Va copiato nel vendor
dell'immagine Android, in /vendor/lib64/hw/, e va impostata la proprieta'

    ro.hardware.hwcomposer=drm

Il vendor dichiara il composer HIDL 2.1 in passthrough, quindi il servizio
generico caricera' hwcomposer.drm.so al posto di hwcomposer.waydroid.so.

Verificare anche le dipendenze dinamiche del .so contro quelle presenti nel
vendor:

    readelf -d hwcomposer.drm.so | grep NEEDED

Se nomina librerie assenti nell'immagine, servono anche quelle — ed e' il
motivo per cui conviene costruire con il target di un device completo invece
che con una GSI.
EOF
