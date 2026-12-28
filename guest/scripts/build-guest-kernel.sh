#!/bin/sh
# Builds the guest kernel: Linux ARM64 for QEMU -M virt, with what Android
# needs.
#
# Run inside the WSL distro, which has the native aarch64 toolchain. The output
# is a single Image file to copy into guest/images/.
#
# Why we do not reuse the kernel from the previous session: that is Microsoft's
# WSL2 tree and it panics immediately on QEMU with "Oops - Undefined
# instruction" -- it depends on the environment WSL's hypervisor sets up. Its
# config is still useful as a reference: it already had binder, binderfs, and
# the right virtio drivers.
#
# Two non-obvious choices:
#
#  - virtio drivers are built **into** the kernel, not as modules. As modules
#    they would require an initramfs just to mount the disk, which is needless
#    complexity at this stage.
#  - DEBUG_INFO_BTF stays off. With gcc 15 BTF generation fails (pahole
#    chokes on the generated DWARF), the same issue that stopped the build in
#    the previous session. Nothing we need depends on BTF.

set -e

# Resolve the script directory HERE, before any cd: below we enter the kernel
# tree, and a relative "dirname $0" would point elsewhere from there.
SCRIPTDIR="$(cd "$(dirname "$0")" && pwd)"
VERSION="${KERNEL_VERSION:-6.18.35}"
SRC="$HOME/linux-$VERSION"
JOBS="${JOBS:-$(nproc)}"

echo "=== kernel $VERSION, $JOBS job paralleli"

if [ ! -d "$SRC" ]; then
    cd "$HOME"
    TARBALL="linux-$VERSION.tar.xz"
    if [ ! -f "$TARBALL" ]; then
        echo "=== scarico $TARBALL"
        MAJOR=$(echo "$VERSION" | cut -d. -f1)
        curl -fL -o "$TARBALL" \
            "https://cdn.kernel.org/pub/linux/kernel/v${MAJOR}.x/$TARBALL"
    fi
    echo "=== estraggo"
    tar -xf "$TARBALL"
fi

cd "$SRC"

# --- ANDROID FORMATS PATCH, BEFORE CONFIGURATION.
#
# Teaches virtio-gpu the formats Android composites with: RGBX_8888 and
# RGBA_8888 map to DRM XBGR8888 and ABGR8888, and the driver only accepted
# HOST_XRGB8888, rejecting the others with ENOENT. The result is drm_hwcomposer
# calling drmModeAddFB2, the kernel replying ENOENT, and the boot console
# staying on screen instead of the UI -- or QEMU saying "Display output is not
# active".
#
# WHY IT LIVES HERE INSTEAD OF BY HAND. For an entire session this change was
# applied manually to the tree, and guest/patches/kernel-virtio-gpu-formati-android.patch
# was only DOCUMENTATION: "patch: Only garbage was found in the patch input".
# Consequence: the working kernel existed only as a binary and NO ONE could
# rebuild it. We learned that the hard way -- two consecutive rebuilds booted
# Android showing nothing because this change was missing. Calling it from
# here is what makes the kernel reproducible from the repo.
#
# Must run before make defconfig because it edits driver sources that must be
# in place at compile time, and failing here costs one second instead of
# thirty minutes.
PATCH_FORMATI="$SCRIPTDIR/patch-kernel-virtio-gpu.sh"
if [ ! -f "$PATCH_FORMATI" ]; then
    echo "FERMO: manca $PATCH_FORMATI, e senza quella modifica Android"
    echo "       avvia senza mostrare nulla. Vedi guest/patches/."
    exit 1
fi
sh "$PATCH_FORMATI" "$SRC"

# Same reason as above: the virtio-snd driver stops sending audio after the
# first stop/prepare cycle and never restarts. The fix lives in source so it
# must be applied before building; without it audio freezes after a few seconds
# of playback. The full rationale is at the top of that script.
PATCH_SUONO="$SCRIPTDIR/patch-kernel-virtio-snd.sh"
if [ ! -f "$PATCH_SUONO" ]; then
    echo "FERMO: manca $PATCH_SUONO, e senza quella modifica l'audio si"
    echo "       ferma dopo pochi secondi e non riparte."
    exit 1
fi
sh "$PATCH_SUONO" "$SRC"

# --- HYPER-V PORT, BEHIND A DEFAULT-OFF SWITCH.
#
# The two patches above are mandatory: without them the kernel is broken. This
# one is not. It is the Hyper-V synthetic timer port (issue #1), research
# material that DOES NOT SHIP: it compiles only with KERNEL_HYPERV=1 in the
# environment, and without that variable it is not even applied.
#
# Being off is not enough to make it harmless, so the switch acts in TWO places
# -- here on the sources and below in .config. Even with the patch already
# applied to the tree (e.g. after an experimental build), without
# CONFIG_HYPERV=y the arm64 defconfig enables nothing: mshyperv.c is excluded
# (arch/arm64/Kbuild gates it on CONFIG_HYPERV) and HYPERV_TIMER stays n.
#
# MEASURED, not inferred: in the rebuilt stock kernel's System.map there is not
# a single hv_stimer or hv_common symbol, and the binary differs from the
# shipped one by 54 bytes, all build timestamps (the date inside UTS_VERSION
# twice, the GNU build-id, the mtime in initramfs cpio headers).
if [ "${KERNEL_HYPERV:-0}" = 1 ]; then
    PATCH_HYPERV="$SCRIPTDIR/patch-kernel-hyperv-stimer.sh"
    if [ ! -f "$PATCH_HYPERV" ]; then
        echo "FERMO: KERNEL_HYPERV=1 ma manca $PATCH_HYPERV."
        exit 1
    fi
    echo "=== KERNEL_HYPERV=1: kernel SPERIMENTALE, non da spedire"
    sh "$PATCH_HYPERV" "$SRC"
fi

echo "=== configurazione di base"
make ARCH=arm64 defconfig

# arm64 `defconfig` already includes PCI_HOST_GENERIC, PL011, and virtio as
# modules. Here we add what is missing and promote boot essentials to builtin.
echo "=== opzioni per QEMU virt e Android"
cat > .config-extra <<'EOF'
# --- virtio, all builtin: no initramfs needed to mount the disk
CONFIG_VIRTIO=y
CONFIG_VIRTIO_PCI=y
CONFIG_VIRTIO_MMIO=y
CONFIG_VIRTIO_BLK=y
CONFIG_VIRTIO_NET=y
CONFIG_VIRTIO_CONSOLE=y
CONFIG_VIRTIO_INPUT=y
CONFIG_VIRTIO_BALLOON=y

# --- virtio-gpu: the reason the whole project exists
CONFIG_DRM=y
CONFIG_DRM_VIRTIO_GPU=y
CONFIG_DRM_VIRTIO_GPU_KMS=y
CONFIG_DRM_FBDEV_EMULATION=y

# --- AUDIO: virtio-snd, and why these four symbols are here.
#
# MEASURED: /dev/snd did not exist in the guest, and the entire cause was in
# config -- defconfig sets SOUND=m, SND=m, SND_PCM=m, and omits
# CONFIG_SND_VIRTIO completely. Without those nodes Android's audio HAL has
# nothing to open, and the rest of the chain (all present: libasound,
# audio.primary.waydroid.so with playback AND capture, policy, ueventd rules)
# sits inert with no explanation.
#
# BUILTIN, NOT MODULES, for the reason already documented three times in this
# file (BRIDGE, legacy tables, IP6_NF_IPTABLES): we only build Image, so an "m"
# symbol is identical to a missing symbol, and the resulting failure never
# names the cause. SND_PCM is explicit even though SND_VIRTIO would select it:
# the point of this list is to state what is needed, not make readers deduce it.
#
# The microphone needs nothing extra here: it comes from QEMU, where
# VIRTIO_SOUND_STREAM_DEFAULT is 2 (stream 0 is output, stream 1 is input).
CONFIG_SOUND=y
CONFIG_SND=y
CONFIG_SND_PCM=y
CONFIG_SND_VIRTIO=y

# --- Android: IPC and the binder device filesystem
CONFIG_ANDROID_BINDER_IPC=y
CONFIG_ANDROID_BINDERFS=y
CONFIG_ANDROID_BINDER_DEVICES="binder,hwbinder,vndbinder"

# --- Android: shared buffers and synchronization
CONFIG_DMABUF_HEAPS=y
CONFIG_DMABUF_HEAPS_SYSTEM=y
CONFIG_DMABUF_HEAPS_CMA=y
CONFIG_SYNC_FILE=y
CONFIG_SW_SYNC=y
CONFIG_UDMABUF=y

# --- containers: Waydroid runs Android inside an LXC container
CONFIG_NAMESPACES=y
CONFIG_UTS_NS=y
CONFIG_IPC_NS=y
CONFIG_USER_NS=y
CONFIG_PID_NS=y
CONFIG_NET_NS=y
CONFIG_CGROUPS=y
CONFIG_CGROUP_DEVICE=y
CONFIG_CGROUP_FREEZER=y
CONFIG_CGROUP_SCHED=y
CONFIG_MEMCG=y
# cgroup **v1** controllers -- the single thing that blocked Android longest.
# Since 6.11 v1 controllers sit behind dedicated symbols and defconfig leaves
# them off because the world moved to v2. But Android's libprocessgroup still
# mounts v1 hierarchies: without these two, the kernel replies
# "cgroup: Unknown subsys name 'memory'" and every service dies in
# createProcessGroup. It worked on WSL because that kernel had them enabled.
#
# Enabling them on the host is not enough: systemd 259 removed v1 support, so
# systemd.unified_cgroup_hierarchy=0 is ignored. Android mounts its own
# hierarchies inside the container, so the kernel must know about them.
CONFIG_MEMCG_V1=y
CONFIG_CPUSETS_V1=y

# PSI: CPU, memory, and I/O pressure stall info. Android 13 requires it: lmkd
# uses it to decide when to kill processes, and without it **exits with status
# 0** -- clean, not an error. init counts those exits and on the fourth, since
# lmkd is critical, kills itself:
#   init: Service 'lmkd' (pid 296) exited with status 0
#   init: critical process 'lmkd' exited 4 times before boot completed
#   init: InitFatalReboot: signal 6
# None of those lines mention PSI, and the system reboot-loops.
#
# Keep PSI_DEFAULT_DISABLED off: if enabled, PSI is compiled in but inert until
# psi=1 is passed on the command line, and lmkd behaves as if it were missing.
CONFIG_PSI=y
# CONFIG_PSI_DEFAULT_DISABLED is not set
CONFIG_OVERLAY_FS=y
CONFIG_FUSE_FS=y
CONFIG_SQUASHFS=y
CONFIG_SQUASHFS_XZ=y
CONFIG_EXT4_FS=y
CONFIG_TMPFS_POSIX_ACL=y
CONFIG_TMPFS_XATTR=y

# --- networking for the container.
#
# Waydroid creates a bridge (waydroid0) and NATs it outbound. Requesting these
# symbols alone is not enough: defconfig keeps them as modules, merge_config
# does not promote them, and since we only build Image the modules do not
# exist. The guest replies "ip link add type bridge: Unknown device type" and
# the session never starts. Dependencies are listed explicitly instead of left
# to deduction: nobody enabled NF_NAT, and without it IP_NF_NAT and the
# MASQUERADE target do not even appear as options.
# Builtin IPV6 matters: BRIDGE declares
#   depends on IPV6 || IPV6=n
# and with IPV6=m that expression evaluates to m, capping BRIDGE at module no
# matter what you ask for. Building only Image means the module does not exist,
# and Waydroid dies on "ip link add type bridge: Unknown device type" -- a line
# that mentions neither IPv6 nor modules.
CONFIG_IPV6=y
CONFIG_BRIDGE=y
CONFIG_LLC=y
CONFIG_STP=y
CONFIG_BRIDGE_NETFILTER=y
CONFIG_VETH=y
CONFIG_TUN=y
CONFIG_MACVLAN=y
# POLICY ROUTING: without this Android has no connectivity beyond its subnet.
# MEASURED in the guest: eth0 comes up with 10.0.2.15/24, gateway 10.0.2.2 and
# DNS 10.0.2.3 respond to ping, yet 1.1.1.1 returns "Network is unreachable"
# and "ip route get 1.1.1.1" does too. The symptom that names the cause is:
#     ip rule show -> Operation not supported on transport endpoint
# i.e. the kernel lacks policy routing.
#
# Android depends on this fundamentally: netd installs the default route in a
# PER-NETWORK table selected by fwmark, not the main table. Without support,
# that route lands in no usable table -- misleadingly, "dumpsys connectivity"
# shows the route under LinkProperties (userspace accounting) while the kernel
# does not have it, and network capabilities never gain VALIDATED because the
# probe never leaves.
#
# CONFIG_IP_MULTIPLE_TABLES depends on CONFIG_IP_ADVANCED_ROUTER: both needed.
CONFIG_IP_ADVANCED_ROUTER=y
CONFIG_IP_MULTIPLE_TABLES=y
CONFIG_NETFILTER=y
CONFIG_NETFILTER_ADVANCED=y
CONFIG_NF_CONNTRACK=y
CONFIG_NF_NAT=y
CONFIG_NF_NAT_MASQUERADE=y
CONFIG_NF_TABLES=y
CONFIG_NF_TABLES_INET=y
CONFIG_NFT_NAT=y
CONFIG_NFT_MASQ=y
CONFIG_NFT_CHAIN_NAT=y
CONFIG_NETFILTER_XTABLES=y
CONFIG_NETFILTER_XT_MATCH_COMMENT=y
CONFIG_NETFILTER_XT_MATCH_CONNTRACK=y
CONFIG_NETFILTER_XT_NAT=y
CONFIG_NETFILTER_XT_TARGET_MASQUERADE=y
# CHECKSUM is genuinely required: waydroid-net.sh adds a mangle rule
#   -j CHECKSUM --checksum-fill
# on DHCP traffic to the container. Without the target, iptables replies
# "Extension CHECKSUM revision 0 not supported, missing kernel module?" and the
# script, running under set -e, aborts and tears down everything it created --
# including the bridge, so the only visible trace is a missing waydroid0.
# Extensions were derived by reading the script rather than guessing one by
# one: it uses ACCEPT, CHECKSUM, MASQUERADE, and -m udp.
CONFIG_NETFILTER_XT_TARGET_CHECKSUM=y
CONFIG_IP_NF_MANGLE=y
# Legacy tables are genuinely required: waydroid-net.sh invokes
# iptables-legacy. In 6.18 they sit behind a new symbol,
# NETFILTER_XTABLES_LEGACY, and without it IP_NF_IPTABLES_LEGACY does not exist
# -- and neither does IP_NF_NAT, which depends on it.
CONFIG_NETFILTER_XTABLES_LEGACY=y
CONFIG_IP_NF_IPTABLES=y
CONFIG_IP_NF_IPTABLES_LEGACY=y
CONFIG_IP_NF_FILTER=y
CONFIG_IP_NF_NAT=y
CONFIG_IP_NF_TARGET_MASQUERADE=y

# --- THE NETWORKING SUBSET ANDROID DECLARES MANDATORY.
#
# ROOT CAUSE, not a hunch. Android's per-network routing scheme has TWO halves:
# netd MARKS packets with fwmark via "-j MARK", and "ip rule" SELECTS the
# routing table based on that mark. The previous fix added IP_ADVANCED_ROUTER
# and IP_MULTIPLE_TABLES, i.e. the selection half. But NETFILTER_XT_TARGET_MARK
# and NETFILTER_XT_MATCH_MARK were both missing, so netd could not mark
# anything: no packet matched the rule selecting the table holding the default
# route.
#
# That caused the seemingly contradictory symptom: "ip rule show" worked,
# routes were installed, yet traffic still never left the subnet. It was a lock
# without its key.
#
# WHERE THIS LIST COMES FROM. Not from guesswork, which already produced one
# necessary-but-insufficient fix. It comes from android-base.config of AOSP
# kernel/configs branch android-5.15: the fragment AOSP defines as settings
# that MUST be present for Android to work, distinct from
# android-recommended.config (nice-to-have improvements).
# Comparison against our config: 260 required, 114 compliant, 127 missing,
# 19 divergent.
#
# WHY ONLY THE NETWORKING SUBSET. Of the 127 missing, these are what netd and
# its iptables-restore rest on. The rest -- filesystem encryption, dm-verity,
# USB gadget, PPP, gamepad, plus ASHMEM and UID_SYS_STATS which do not exist in
# mainline -- are unrelated to this defect, and enabling them would trade boot
# risk for conformance nothing exercises. They are recorded as a declared gap
# instead of being silently ignored.
#
# WHY SOME ARE MODULE-TO-BUILTIN PROMOTIONS. We build only Image with no
# installed modules: an "m" symbol is identical to a missing symbol. This bug
# bit us three times in this project -- BRIDGE, legacy tables, and now
# IP6_NF_IPTABLES -- so it is a rule: inside this file "m" does not exist.
#
# NETFILTER_XT_MATCH_QUOTA2 and QUOTA2_LOG are excluded: AOSP requires them but
# they are out-of-tree patches absent from mainline 6.18. Android uses them for
# mobile data quotas, which an emulator on Wi-Fi does not exercise.

# xtables matches and targets used by netd in its rules.
#     xt_owner is the per-UID match behind the per-app firewall;
#     MARK and CONNMARK are the packet-MARKING half (see above);
#     IDLETIMER is the network inactivity timer; TPROXY and socket serve
#     clatd and transparent proxying.
CONFIG_NETFILTER_XT_MATCH_BPF=y
CONFIG_NETFILTER_XT_MATCH_CONNLIMIT=y
CONFIG_NETFILTER_XT_MATCH_CONNMARK=y
CONFIG_NETFILTER_XT_MATCH_HASHLIMIT=y
CONFIG_NETFILTER_XT_MATCH_HELPER=y
CONFIG_NETFILTER_XT_MATCH_IPRANGE=y
CONFIG_NETFILTER_XT_MATCH_LENGTH=y
CONFIG_NETFILTER_XT_MATCH_LIMIT=y
CONFIG_NETFILTER_XT_MATCH_MAC=y
CONFIG_NETFILTER_XT_MATCH_MARK=y
CONFIG_NETFILTER_XT_MATCH_OWNER=y
CONFIG_NETFILTER_XT_MATCH_PKTTYPE=y
CONFIG_NETFILTER_XT_MATCH_POLICY=y
CONFIG_NETFILTER_XT_MATCH_QUOTA=y
CONFIG_NETFILTER_XT_MATCH_SOCKET=y
CONFIG_NETFILTER_XT_MATCH_STATE=y
CONFIG_NETFILTER_XT_MATCH_STATISTIC=y
CONFIG_NETFILTER_XT_MATCH_STRING=y
CONFIG_NETFILTER_XT_MATCH_TIME=y
CONFIG_NETFILTER_XT_MATCH_U32=y
CONFIG_NETFILTER_XT_TARGET_CLASSIFY=y
CONFIG_NETFILTER_XT_TARGET_CONNMARK=y
CONFIG_NETFILTER_XT_TARGET_CONNSECMARK=y
CONFIG_NETFILTER_XT_TARGET_CT=y
CONFIG_NETFILTER_XT_TARGET_IDLETIMER=y
CONFIG_NETFILTER_XT_TARGET_MARK=y
CONFIG_NETFILTER_XT_TARGET_NFLOG=y
CONFIG_NETFILTER_XT_TARGET_NFQUEUE=y
CONFIG_NETFILTER_XT_TARGET_SECMARK=y
CONFIG_NETFILTER_XT_TARGET_TCPMSS=y
CONFIG_NETFILTER_XT_TARGET_TPROXY=y
CONFIG_NETFILTER_XT_TARGET_TRACE=y

# conntrack helpers and socket lookup: NF_SOCKET_IPV4 and IPV6 are
#     dependencies of the socket match; without them it does not even appear
#     as an option.
CONFIG_NF_CONNTRACK_AMANDA=y
CONFIG_NF_CONNTRACK_FTP=y
CONFIG_NF_CONNTRACK_H323=y
CONFIG_NF_CONNTRACK_IRC=y
CONFIG_NF_CONNTRACK_NETBIOS_NS=y
CONFIG_NF_CONNTRACK_PPTP=y
CONFIG_NF_CONNTRACK_SANE=y
CONFIG_NF_CONNTRACK_SECMARK=y
CONFIG_NF_CONNTRACK_TFTP=y
CONFIG_NF_CT_NETLINK=y
CONFIG_NF_CT_PROTO_DCCP=y
CONFIG_NF_SOCKET_IPV4=y
CONFIG_NF_SOCKET_IPV6=y

# IPv4 tables populated by netd besides nat and mangle: raw, security, and
#     REJECT, NETMAP, REDIRECT targets used in its chains.
CONFIG_IP_NF_ARPFILTER=y
CONFIG_IP_NF_ARPTABLES=y
CONFIG_IP_NF_ARP_MANGLE=y
CONFIG_IP_NF_MATCH_ECN=y
CONFIG_IP_NF_MATCH_TTL=y
CONFIG_IP_NF_RAW=y
CONFIG_IP_NF_SECURITY=y
CONFIG_IP_NF_TARGET_NETMAP=y
CONFIG_IP_NF_TARGET_REDIRECT=y
CONFIG_IP_NF_TARGET_REJECT=y

# IPv6, which Android does not treat as optional. IPV6_MULTIPLE_TABLES is the
#     twin of IP_MULTIPLE_TABLES: without it per-network routing is v4-only.
CONFIG_INET6_ESP=y
CONFIG_INET6_IPCOMP=y
CONFIG_IP6_NF_MATCH_RPFILTER=y
CONFIG_IP6_NF_RAW=y
CONFIG_IP6_NF_TARGET_REJECT=y
CONFIG_IPV6_MIP6=y
CONFIG_IPV6_MULTIPLE_TABLES=y
CONFIG_IPV6_OPTIMISTIC_DAD=y
CONFIG_IPV6_ROUTER_PREF=y
CONFIG_IPV6_ROUTE_INFO=y
CONFIG_IPV6_VTI=y
CONFIG_IP6_NF_FILTER=y
CONFIG_IP6_NF_IPTABLES=y
#     IP6_NF_IPTABLES_LEGACY is absent from android-base.config because that
#     split did not exist in AOSP's 5.15. In 6.18 all legacy IPv6 tables --
#     FILTER, MANGLE, RAW, SECURITY -- declare "depends on
#     IP6_NF_IPTABLES_LEGACY", so as a module it drags every child down to
#     module regardless of what you request. Same lesson as
#     IP_NF_IPTABLES_LEGACY repeated on IPv6, caught by the script check
#     instead of at boot.
CONFIG_IP6_NF_IPTABLES_LEGACY=y
CONFIG_IP6_NF_MANGLE=y

# diag sockets: netd calls SOCK_DESTROY to tear down connections when a
#     network drops, and without INET_DIAG_DESTROY that call fails.
CONFIG_INET_DIAG_DESTROY=y
CONFIG_INET_ESP=y
CONFIG_INET_UDP_DIAG=y

# XFRM (IPsec): VPN and per-interface marked traffic.
CONFIG_NET_IPGRE_DEMUX=y
CONFIG_NET_IPVTI=y
CONFIG_NET_KEY=y
CONFIG_XFRM_INTERFACE=y
CONFIG_XFRM_MIGRATE=y
CONFIG_XFRM_STATISTICS=y
CONFIG_XFRM_USER=y

# traffic control with BPF classifier: how netd accounts traffic per app.
CONFIG_NET_CLS_BPF=y
CONFIG_NET_CLS_U32=y
CONFIG_NET_EMATCH=y
CONFIG_NET_EMATCH_U32=y
CONFIG_NET_SCH_HTB=y
CONFIG_NET_SCH_INGRESS=y

# ciphers required by XFRM, promoted from module to builtin for the reason
#     above: we only build Image.
CONFIG_CRYPTO_CHACHA20POLY1305=y
CONFIG_CRYPTO_NULL=y
CONFIG_CRYPTO_XCBC=y
CONFIG_CRYPTO_CBC=y
CONFIG_CRYPTO_CMAC=y
CONFIG_CRYPTO_CTR=y
CONFIG_CRYPTO_GCM=y
CONFIG_CRYPTO_MD5=y
CONFIG_CRYPTO_SHA1=y
CONFIG_CRYPTO_SHA256=y

# rest of the networking subset.
CONFIG_DUMMY=y

# --- SELinux, which Android does not treat as optional.
#
# Without SELinux in the kernel, servicemanager, hwservicemanager, and
# vndservicemanager all abort at boot: they CHECK on opening SELinux state and
# call abort() on failure. Nobody becomes binder context manager, every process
# blocks on
#   ProcessState: Not able to get context object on /dev/binder
# and the first service with reboot_on_failure -- vold -- brings the system
# down. The top-level symptom is "reboot: Restarting system with command
# 'vold-failed'", which mentions neither SELinux nor binder.
#
# The missing sign shows up in ueventd:
#   Cannot get SELinux label on '/dev/dri/renderD128': No data available
# i.e. ENODATA on the security.selinux xattr, which only exists with SELinux
# enabled.
#
# On Waydroid this went unnoticed because the container saw the host's
# /sys/fs/selinux, and Ubuntu kernels compile SELinux in even when using
# AppArmor.
#
# CONFIG_LSM must be rewritten, not just supplemented: enabling SECURITY_SELINUX
# alone is not enough -- the module must appear in the active LSM list, or it
# sits compiled in and inert.
CONFIG_SECURITY=y
CONFIG_SECURITY_NETWORK=y
CONFIG_SECURITY_SELINUX=y
CONFIG_SECURITY_SELINUX_BOOTPARAM=y
CONFIG_SECURITY_SELINUX_DEVELOP=y
CONFIG_LSM="lockdown,yama,loadpin,safesetid,selinux,bpf"

# --- BTF off: generation fails with gcc 15, and it is not needed here
# CONFIG_DEBUG_INFO_BTF is not set
CONFIG_DEBUG_INFO_NONE=y
EOF

# Second half of the switch. CONFIG_HYPERV does not appear in arm64 defconfig
# and nothing else selects it, so this line -- and only this line -- brings
# arch/arm64/hyperv/ into the build and, via the def_bool opened by the patch,
# HYPERV_TIMER.
#
# HYPERV_VMBUS stays off intentionally: this guest has no VMBus (no ACPI, no
# device tree node), which is why the patch adds a standalone initcall to bring
# up clocksource and stimer by itself.
if [ "${KERNEL_HYPERV:-0}" = 1 ]; then
    cat >> .config-extra <<'EOF'

# --- winq: Hyper-V synthetic timer (issue #1), EXPERIMENTAL
CONFIG_HYPERV=y
EOF
fi

./scripts/kconfig/merge_config.sh -m .config .config-extra
make ARCH=arm64 olddefconfig

echo "=== verifica delle opzioni che contano"
fail=0
for sym in DRM_VIRTIO_GPU VIRTIO_BLK VIRTIO_NET VIRTIO_INPUT ANDROID_BINDER_IPC \
           ANDROID_BINDERFS DMABUF_HEAPS SW_SYNC OVERLAY_FS EXT4_FS PCI_HOST_GENERIC \
           BRIDGE VETH NF_CONNTRACK NF_NAT IP_NF_NAT IPV6 \
           NETFILTER_XTABLES_LEGACY IP_NF_IPTABLES_LEGACY \
           NETFILTER_XT_TARGET_CHECKSUM IP_NF_MANGLE MEMCG_V1 CPUSETS_V1 \
           SECURITY SECURITY_SELINUX SECURITY_NETWORK PSI \
           IP_ADVANCED_ROUTER IP_MULTIPLE_TABLES \
           NETFILTER_XT_TARGET_MARK NETFILTER_XT_MATCH_MARK \
           NETFILTER_XT_MATCH_OWNER NETFILTER_XT_TARGET_IDLETIMER \
           NETFILTER_XT_MATCH_SOCKET NF_SOCKET_IPV4 NF_SOCKET_IPV6 \
           INET_DIAG_DESTROY INET_UDP_DIAG IPV6_MULTIPLE_TABLES \
           IP6_NF_IPTABLES IP6_NF_FILTER IP6_NF_MANGLE IP_NF_RAW \
           NET_CLS_BPF NET_SCH_INGRESS XFRM_USER \
           SOUND SND SND_PCM SND_VIRTIO; do
    if grep -q "^CONFIG_$sym=y" .config; then
        printf "  %-22s y\n" "$sym"
    else
        printf "  %-22s MANCANTE o modulo: %s\n" "$sym" \
            "$(grep -E "^(CONFIG_$sym=|# CONFIG_$sym is)" .config || echo assente)"
        fail=1
    fi
done
# SECURITY_SELINUX=y is not enough: if selinux is not in the active LSM list,
# it stays compiled in and disabled, failing identically to a kernel without
# SELinux.
lsm_line=$(grep '^CONFIG_LSM=' .config || echo '(assente)')
if ! printf '%s' "$lsm_line" | grep -q selinux; then
    printf "  %-22s selinux assente dalla lista: %s\n" "LSM" "$lsm_line"
    fail=1
else
    printf "  %-22s %s\n" "LSM" "$lsm_line"
fi

# With the switch on, verify both ported symbols like all the others:
# HYPERV_TIMER is a def_bool (cannot be requested manually), so if the Kconfig
# patch were missing it would silently stay n -- yielding a kernel with Hyper-V
# and no timer, i.e. completely useless.
if [ "${KERNEL_HYPERV:-0}" = 1 ]; then
    for sym in HYPERV HYPERV_TIMER; do
        if grep -q "^CONFIG_$sym=y" .config; then
            printf "  %-22s y\n" "$sym"
        else
            printf "  %-22s MANCANTE: %s\n" "$sym" \
                "$(grep -E "^(CONFIG_$sym=|# CONFIG_$sym is)" .config || echo assente)"
            fail=1
        fi
    done
fi

if [ "$fail" != 0 ]; then
    echo "FERMO: opzioni indispensabili non abilitate. Il boot fallirebbe o"
    echo "       Android non partirebbe; meglio accorgersene ora che dopo"
    echo "       trenta minuti di compilazione."
    exit 1
fi

echo "=== compilazione del kernel"
make ARCH=arm64 -j"$JOBS" Image

# Modules are built anyway even though everything boot-critical is builtin.
# The reason is the bridge lesson: any symbol defconfig leaves as a module
# becomes an unexplained runtime failure when modules are not installed.
# Building them costs a few minutes and closes the whole class of bug instead
# of reopening it at the next forgotten symbol.
echo "=== compilazione dei moduli"
make ARCH=arm64 -j"$JOBS" modules

ls -la arch/arm64/boot/Image
echo "=== moduli compilati: $(find . -name '*.ko*' | wc -l)"
echo "=== fatto: $SRC/arch/arm64/boot/Image"

if [ "${KERNEL_HYPERV:-0}" = 1 ]; then
    echo
    echo "=== ATTENZIONE: questo NON e' il kernel da spedire."
    echo "    Non sovrascrivere guest/images/kernel-guest-arm64: quello e' il"
    echo "    kernel di serie. Questo va accanto, con un nome che lo dica"
    echo "    (kernel-guest-arm64.hv-stimer)."
    echo
    echo "    E non fa nulla da solo. Perche' rilevi Hyper-V serve"
    echo "    'hyperv.force=1' sulla riga di comando del guest, e perche' non"
    echo "    muoia serve il grant delle funzioni sintetiche lato QEMU"
    echo "    (qemu/patches/qemu-hv-sintetici.patch, attivo di default dalla 0.2.3)."
fi
