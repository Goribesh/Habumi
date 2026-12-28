#!/bin/sh
# Ports Hyper-V's synthetic timer (stimer0) to the ARM64 guest kernel.
#
# NOT SHIPPED. The stock kernel contains none of this: this script is only
# invoked with KERNEL_HYPERV=1 set for build-guest-kernel.sh, and without that
# variable the resulting kernel is identical to the standard one. It is
# research material for issue #1, kept reproducible until field results justify
# shipping it.
#
# WHY IT EXISTS. On X1P-42 (Surface Pro 12), Hyper-V virtualizes the
# architectural timer for WHP partitions without synthetic features and drops
# interrupts: the guest sits waiting for a timer that never arrives and boot
# stretches from 5 seconds to two hours. Granting synthetic features to the
# partition (qemu/patches/qemu-hv-sintetici.patch) fixes the host; this is the
# other half, on the guest side, stopping reliance on the broken timer and
# using Hyper-V stimer0 plus the TSC page instead. Measured: the guest runs on
# stimer (PPI 24) and the TSC page, booting in 21.6 s on a healthy machine.
#
# WHAT IT TOUCHES, and why each of the four files:
#
#  1. drivers/hv/Kconfig -- HYPERV_TIMER is "def_bool HYPERV && X86". The
#     driver is already written to be multi-arch (it has the full per-cpu IRQ
#     path that x86 does not use), yet on ARM64 it was never compiled.
#
#  2. drivers/clocksource/hyperv_timer.c -- the ACPI path assumes ACPI tables.
#     A guest booted with -kernel on QEMU virt has only a device tree:
#     CONFIG_ACPI=y but acpi_disabled at runtime, so acpi_register_gsi would
#     fail. We add an OF path mapping the PPI directly onto the GIC domain, and
#     a standalone initcall because on x86 clocksource and stimer are started by
#     the VMBus chain and there is no VMBus here at all (no ACPI, no DT node):
#     without it the synthetic timer would be compiled in and never used.
#
#  3. arch/arm64/include/asm/hyperv_timer.h -- NEW, the ARM64 counterpart of the
#     x86 header. hyperv_timer.c uses three x86-isms: hv_get_raw_timer,
#     hv_raw_get_msr, and __bss_decrypted. On ARM64 the first is the
#     architectural counter, the second equals the normal path (no paravisor to
#     bypass), and the third is an SEV attribute unneeded here.
#
#  4. arch/arm64/hyperv/mshyperv.c -- detection. Neither stock method sees this
#     environment: there is no ACPI, and the SMCCC hypervisor UUID is QEMU's,
#     not Hyper-V's. Yet synthetic features really are granted to the partition
#     and hypercalls respond. So we add a command-line parameter, OFF BY
#     DEFAULT.
#
# WHY A PARAMETER INSTEAD OF A HARDCODE. For a week this tree carried
# "return true" in place of SMCCC detection, with a comment saying not to
# commit it. A kernel compiled that way executes Hyper-V hypercalls in every
# environment: wherever the partition lacks synthetic features -- i.e.
# everywhere without the QEMU patch -- it dies at boot. Anyone rebuilding from
# that tree would have produced a broken kernel without knowing it. With
# hyperv.force the default is stock behavior and forcing is an explicit choice
# on the guest command line.
#
# THIS SCRIPT DISARMS THAT HARDCODE if found: that is why it exists.
#
# IDEMPOTENT: re-running on an already-patched tree does nothing and exits 0.
set -eu

ALBERO="${1:-}"
if [ -z "$ALBERO" ] || [ ! -d "$ALBERO/drivers/clocksource" ]; then
    echo "uso: $0 <albero-del-kernel>"
    echo "     esempio: $0 \$HOME/linux-6.18.35"
    exit 1
fi

KCONFIG="$ALBERO/drivers/hv/Kconfig"
TIMER="$ALBERO/drivers/clocksource/hyperv_timer.c"
MSHV="$ALBERO/arch/arm64/hyperv/mshyperv.c"
HEADER="$ALBERO/arch/arm64/include/asm/hyperv_timer.h"
for f in "$KCONFIG" "$TIMER" "$MSHV"; do
    [ -f "$f" ] || { echo "FERMO: manca $f"; exit 1; }
done

fatto=0

# --- 0. test hardcode, if still left in the tree ----------------------------
# Goes first: a tree carrying "return true" produces a kernel that dies at boot
# wherever the grant is absent, which is the costliest of the five defects.
if grep -q 'WINQ: prova forzata' "$MSHV"; then
    python3 - "$MSHV" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = "\treturn true; /* WINQ: prova forzata, non committare */\n"
b = "\treturn arm_smccc_hypervisor_has_uuid(&hyperv_uuid);\n"
if a not in t:
    sys.exit("la forzatura c'e' ma non nella forma attesa: guardare a mano")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  0/5 forzatura di prova: DISINNESCATA, rimessa la rilevazione SMCCC"
    fatto=1
else
    echo "  0/5 forzatura di prova: assente"
fi

# --- 1. HYPERV_TIMER on ARM64 as well ---------------------------------------
if grep -q 'def_bool HYPERV && (X86 || ARM64)' "$KCONFIG"; then
    echo "  1/5 Kconfig: gia' aperto ad ARM64"
else
    python3 - "$KCONFIG" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = "config HYPERV_TIMER\n\tdef_bool HYPERV && X86\n"
b = "config HYPERV_TIMER\n\tdef_bool HYPERV && (X86 || ARM64)\n"
if a not in t:
    sys.exit("HYPERV_TIMER non e' nella forma attesa: albero diverso da 6.18?")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  1/5 Kconfig: HYPERV_TIMER aperto ad ARM64"
    fatto=1
fi

# --- 2. the ARM64 header, if absent -----------------------------------------
if [ -f "$HEADER" ]; then
    echo "  2/5 asm/hyperv_timer.h: gia' presente"
else
    mkdir -p "$(dirname "$HEADER")"
    cat > "$HEADER" <<'EOF'
/* SPDX-License-Identifier: GPL-2.0 */
/*
 * winq (issue #1 experiment): ARM64 counterpart of the x86 header. The raw
 * timer read for Hyper-V stimer is the architectural counter.
 *
 * The two shims below cover x86-isms used by hyperv_timer.c:
 *  - hv_raw_get_msr on x86 reads the MSR bypassing the paravisor; on ARM64
 *    there is no paravisor and the normal path (hv_get_msr -> hv_get_vpreg)
 *    IS the raw path.
 *  - __bss_decrypted is x86's SEV attribute for unencrypted shared memory; on
 *    ARM64 without encrypted memory the attribute is empty.
 */
#ifndef _ASM_ARM64_HYPERV_TIMER_H
#define _ASM_ARM64_HYPERV_TIMER_H

#include <clocksource/arm_arch_timer.h>
#include <asm/mshyperv.h>

#define hv_get_raw_timer() arch_timer_read_counter()

#ifndef hv_raw_get_msr
#define hv_raw_get_msr(reg) hv_get_msr(reg)
#endif

#ifndef __bss_decrypted
#define __bss_decrypted
#endif

#endif
EOF
    echo "  2/5 asm/hyperv_timer.h: creato"
    fatto=1
fi

# --- 3. hyperv_timer.c: OF path and standalone initcall ---------------------
# The guard checks hv_setup_stimer0_irq_of, not HYPERV_STIMER0_VECTOR: that
# name already appears in the stock file (it is the vector the ACPI path passes
# to acpi_register_gsi, defined on x86 in asm/mshyperv.h), so using it as a
# marker would always report "already done" and skip the step. Caught by the
# verification block at the end of this script on the first run against a
# clean tree.
if grep -q 'hv_setup_stimer0_irq_of' "$TIMER"; then
    echo "  3/5 hyperv_timer.c: gia' modificato"
else
    python3 - "$TIMER" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
n = 0

def sostituisci(prima, dopo, cosa):
    global t, n
    if prima not in t:
        sys.exit("ancora non trovata (%s): albero diverso da 6.18?" % cosa)
    t = t.replace(prima, dopo, 1)
    n += 1

# 3a. PPI vector and device tree includes
a = "#include <asm/mshyperv.h>\n\nstatic struct clock_event_device __percpu *hv_clock_event;\n"
b = ("#include <asm/mshyperv.h>\n"
     "\n"
     "/*\n"
     " * winq (issue #1 experiment): on ARM64 the stimer0 direct-mode vector\n"
     " * is a GIC INTID chosen by THE GUEST, not an architecture constant. On\n"
     " * QEMU's virt machine the occupied PPIs are 23 (PMU), 26-28, and 30\n"
     " * (architectural timers): 24 is free.\n"
     " */\n"
     "#ifdef CONFIG_ARM64\n"
     "#include <linux/of.h>\n"
     "#include <linux/of_irq.h>\n"
     "#include <linux/irqdomain.h>\n"
     "#define HYPERV_STIMER0_VECTOR\t24\n"
     "#endif\n"
     "\n"
     "static struct clock_event_device __percpu *hv_clock_event;\n")
sostituisci(a, b, "include e vettore")

# 3b. OF path alongside the ACPI path
a = "void __weak hv_remove_stimer0_handler(void)\n{\n};\n\n#ifdef CONFIG_ACPI\n"
b = ("void __weak hv_remove_stimer0_handler(void)\n"
     "{\n"
     "};\n"
     "\n"
     "#ifdef CONFIG_ARM64\n"
     "/*\n"
     " * winq: the ACPI path below assumes tables, and a guest booted with\n"
     " * -kernel on QEMU virt only has a device tree (CONFIG_ACPI=y but\n"
     " * acpi_disabled at runtime, so acpi_register_gsi would fail). Map the\n"
     " * PPI directly onto the GIC domain: same path the device tree would\n"
     " * take, without requiring a node that does not exist.\n"
     " */\n"
     "static bool stimer0_da_acpi;\n"
     "\n"
     "static int hv_setup_stimer0_irq_of(void)\n"
     "{\n"
     "\tstruct device_node *gic;\n"
     "\tstruct irq_fwspec fwspec;\n"
     "\tint ret;\n"
     "\n"
     "\tgic = of_find_compatible_node(NULL, NULL, \"arm,gic-v3\");\n"
     "\tif (!gic) {\n"
     "\t\tpr_err(\"stimer0: GIC v3 non trovato nel device tree\\n\");\n"
     "\t\treturn -ENODEV;\n"
     "\t}\n"
     "\tfwspec.fwnode = of_node_to_fwnode(gic);\n"
     "\tfwspec.param_count = 3;\n"
     "\tfwspec.param[0] = 1;\t/* GIC_PPI */\n"
     "\tfwspec.param[1] = HYPERV_STIMER0_VECTOR - 16;\n"
     "\tfwspec.param[2] = IRQ_TYPE_EDGE_RISING;\n"
     "\tstimer0_irq = irq_create_fwspec_mapping(&fwspec);\n"
     "\tof_node_put(gic);\n"
     "\tif (stimer0_irq <= 0) {\n"
     "\t\tpr_err(\"stimer0: mappatura della PPI %d fallita\\n\",\n"
     "\t\t       HYPERV_STIMER0_VECTOR);\n"
     "\t\tstimer0_irq = -1;\n"
     "\t\treturn -EINVAL;\n"
     "\t}\n"
     "\tret = request_percpu_irq(stimer0_irq, hv_stimer0_percpu_isr,\n"
     "\t\t\"Hyper-V stimer0\", &stimer0_evt);\n"
     "\tif (ret) {\n"
     "\t\tpr_err(\"stimer0: request_percpu_irq %d fallita, %d\\n\",\n"
     "\t\t       stimer0_irq, ret);\n"
     "\t\tstimer0_irq = -1;\n"
     "\t}\n"
     "\treturn ret;\n"
     "}\n"
     "#endif\n"
     "\n"
     "#ifdef CONFIG_ACPI\n")
sostituisci(a, b, "via OF")

# 3c. branch: without ACPI at runtime, go through device tree
a = "\tint ret;\n\n\tret = acpi_register_gsi(NULL, HYPERV_STIMER0_VECTOR,\n"
b = ("\tint ret;\n"
     "\n"
     "#ifdef CONFIG_ARM64\n"
     "\tif (acpi_disabled)\n"
     "\t\treturn hv_setup_stimer0_irq_of();\n"
     "\tstimer0_da_acpi = true;\n"
     "#endif\n"
     "\tret = acpi_register_gsi(NULL, HYPERV_STIMER0_VECTOR,\n")
sostituisci(a, b, "bivio ACPI/OF")

# 3d. removal: only unregister from ACPI what was registered there
a = ("\t\tfree_percpu_irq(stimer0_irq, &stimer0_evt);\n"
     "\t\tacpi_unregister_gsi(stimer0_irq);\n")
b = ("\t\tfree_percpu_irq(stimer0_irq, &stimer0_evt);\n"
     "#ifdef CONFIG_ARM64\n"
     "\t\tif (stimer0_da_acpi)\n"
     "\t\t\tacpi_unregister_gsi(stimer0_irq);\n"
     "#else\n"
     "\t\tacpi_unregister_gsi(stimer0_irq);\n"
     "#endif\n")
sostituisci(a, b, "rimozione simmetrica")

# 3e. standalone initcall, since there is no VMBus to start the chain here
a = "\nvoid __init hv_remap_tsc_clocksource(void)\n"
b = ("\n#ifdef CONFIG_ARM64\n"
     "/*\n"
     " * winq: on x86 clocksource and stimer are started by the VMBus chain.\n"
     " * This guest has no VMBus (no ACPI, no device tree node): without\n"
     " * something calling hv_init_clocksource and hv_stimer_alloc, the\n"
     " * synthetic timer would stay compiled in and unused. The initcall is\n"
     " * late on purpose: percpu IRQs need the GIC and cpuhp already up.\n"
     " */\n"
     "static int __init hv_stimer_autonomo_init(void)\n"
     "{\n"
     "\tif (!hv_is_hyperv_initialized())\n"
     "\t\treturn 0;\n"
     "\thv_init_clocksource();\n"
     "\treturn hv_stimer_alloc(true);\n"
     "}\n"
     "device_initcall(hv_stimer_autonomo_init);\n"
     "#endif\n"
     "\nvoid __init hv_remap_tsc_clocksource(void)\n")
sostituisci(a, b, "initcall autonoma")

if n != 5:
    sys.exit("applicate %d modifiche su 5" % n)
open(p, "w", encoding="utf-8", newline="\n").write(t)
PY
    echo "  3/5 hyperv_timer.c: via OF, bivio, rimozione e initcall autonoma"
    fatto=1
fi

# --- 4. command-line detection ----------------------------------------------
if grep -q 'hyperv.force' "$MSHV"; then
    echo "  4/5 mshyperv.c: parametro hyperv.force gia' presente"
else
    python3 - "$MSHV" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
n = 0

def sostituisci(prima, dopo, cosa):
    global t, n
    if prima not in t:
        sys.exit("ancora non trovata (%s): albero diverso da 6.18?" % cosa)
    t = t.replace(prima, dopo, 1)
    n += 1

# 4a. include for kstrtobool
a = "#include <linux/cpuhotplug.h>\n"
b = "#include <linux/cpuhotplug.h>\n#include <linux/kstrtox.h>\n"
sostituisci(a, b, "include kstrtox")

# 4b. the parameter, alongside the two stock detection paths
a = "static bool __init hyperv_detect_via_smccc(void)\n"
b = ("/*\n"
     " * winq (issue #1 experiment): neither detection path above sees this\n"
     " * environment. The guest runs on QEMU with WHPX: there is no ACPI\n"
     " * (-kernel boot, device tree only) and the SMCCC hypervisor UUID is\n"
     " * QEMU's, the mediator. Yet Hyper-V truly sits underneath, and with the\n"
     " * synthetic-features grant (SyntheticProcessorFeaturesBanks, see\n"
     " * qemu/patches/qemu-hv-sintetici.patch) hypercalls respond.\n"
     " *\n"
     " * OFF BY DEFAULT, and not out of formality: a kernel that always\n"
     " * detected Hyper-V would execute hv_get_vpreg even where the partition\n"
     " * lacks synthetic features (everywhere without that grant), dying at\n"
     " * boot.\n"
     " */\n"
     "static bool hyperv_forzato __initdata;\n"
     "\n"
     "static int __init hyperv_imposta_forzatura(char *arg)\n"
     "{\n"
     "\tif (!arg) {\n"
     "\t\thyperv_forzato = true;\n"
     "\t\treturn 0;\n"
     "\t}\n"
     "\treturn kstrtobool(arg, &hyperv_forzato);\n"
     "}\n"
     "early_param(\"hyperv.force\", hyperv_imposta_forzatura);\n"
     "\n"
     "static bool __init hyperv_detect_via_smccc(void)\n")
sostituisci(a, b, "parametro hyperv.force")

# 4c. branch in hyperv_init
a = ("\tif (!hyperv_detect_via_acpi() && !hyperv_detect_via_smccc())\n"
     "\t\treturn 0;\n")
b = ("\tif (hyperv_forzato)\n"
     "\t\tpr_info(\"Hyper-V: rilevazione forzata da hyperv.force\\n\");\n"
     "\telse if (!hyperv_detect_via_acpi() && !hyperv_detect_via_smccc())\n"
     "\t\treturn 0;\n")
sostituisci(a, b, "bivio in hyperv_init")

if n != 3:
    sys.exit("applicate %d modifiche su 3" % n)
open(p, "w", encoding="utf-8", newline="\n").write(t)
PY
    echo "  4/5 mshyperv.c: aggiunto il parametro hyperv.force, spento di default"
    fatto=1
fi

# --- 5. always verify: that is the point of this script ---------------------
echo "=== verifica"
mancanti=0
for coppia in \
    "$KCONFIG:def_bool HYPERV && (X86 || ARM64)" \
    "$TIMER:define HYPERV_STIMER0_VECTOR" \
    "$TIMER:hv_setup_stimer0_irq_of" \
    "$TIMER:stimer0_da_acpi" \
    "$TIMER:hv_stimer_autonomo_init" \
    "$HEADER:hv_get_raw_timer" \
    "$MSHV:hyperv.force" \
    "$MSHV:hyperv_forzato" \
    "$MSHV:arm_smccc_hypervisor_has_uuid"; do
    f="${coppia%%:*}"
    s="${coppia#*:}"
    if [ -f "$f" ] && grep -qF "$s" "$f"; then
        printf "  %-38s %s\n" "$s" "in $(basename "$f")"
    else
        printf "  %-38s MANCANTE in %s\n" "$s" "$(basename "$f")"
        mancanti=1
    fi
done
# And the inverse: confirm the hardcode is ABSENT. That is half the reason this
# script exists, so verify instead of assuming.
if grep -q 'WINQ: prova forzata' "$MSHV"; then
    printf "  %-38s ANCORA PRESENTE in mshyperv.c\n" "forzatura di prova"
    mancanti=1
else
    printf "  %-38s assente, come deve essere\n" "forzatura di prova"
fi
[ "$mancanti" -eq 0 ] || { echo "FERMO: la modifica non e' completa."; exit 1; }
[ "$fatto" -eq 1 ] && echo "=== modifica applicata" || echo "=== nulla da fare, era gia' applicata"
exit 0
