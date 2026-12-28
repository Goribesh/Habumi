#!/bin/bash
# app/scripts/test-shell.sh -- shell unit tests, no VM required.
#
# Must run in MSYS2 CLANGARM64, not Git Bash: 'clang' is either missing there
# or belongs to another subsystem. Use an absolute path because that shell
# starts in its own home directory:
#   MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <project-root>/app/scripts/test-shell.sh"
set -euo pipefail
cd "$(dirname "$0")/../shell"

esito=0
for prova in log config vm dpi adb apk file drop archive clipboard-frame variants data hyperv app-target app-library orientation; do
    if [ ! -f "test-$prova.c" ]; then
        continue
    fi
    # DEPENDENCIES ARE EXECUTABLE BOUNDARY DOCUMENTATION: if a module starts
    # calling something not listed on its line, the test fails to compile.
    # That is how "drop.c does not depend on vm.c" stays true instead of just
    # written down. log.c has depended on archive.c since 2026-08-04, so
    # anything linking log.c also links archive.c.
    extra="log.c archive.c"
    if [ "$prova" = "log" ]; then extra="archive.c"; fi
    # config.c calls var_da_testo (variants.c) for the "variant" key: anything
    # linking config.c, directly or via extra, must also link variants.c, or
    # linking fails with "undefined symbol: var_da_testo" regardless of what
    # the individual test calls.
    if [ "$prova" = "config" ]; then extra="log.c archive.c variants.c"; fi
    if [ "$prova" = "vm" ]; then extra="log.c archive.c config.c adb.c variants.c commands.c dpi.c pipe.c session.c -lbcrypt"; fi
    if [ "$prova" = "dpi" ]; then extra="log.c archive.c config.c variants.c"; fi
    if [ "$prova" = "adb" ]; then extra="log.c archive.c config.c variants.c"; fi
    if [ "$prova" = "apk" ]; then extra="log.c archive.c config.c adb.c variants.c"; fi
    # file.c and archive.c neither log nor spawn processes: pure functions plus
    # two Win32 calls, zero dependencies on other shell modules.
    if [ "$prova" = "file" ]; then extra=""; fi
    if [ "$prova" = "archive" ]; then extra=""; fi
    # clipboard-frame.c is PURE: no Winsock, no windows.h, no shell modules --
    # only <stdint.h> <stdbool.h> <string.h> <stddef.h>. This empty line is
    # the executable boundary: if it ever calls the logger or opens a socket,
    # its test stops compiling. Framing and echo guard are tested in
    # milliseconds without a VM or emulator.
    if [ "$prova" = "clipboard-frame" ]; then extra=""; fi
    # variants.c is PURE like clipboard-frame.c: no Win32, no networking, no
    # shell modules. This empty line enforces that boundary.
    if [ "$prova" = "variants" ]; then extra=""; fi
    # hyperv.c depends on NOTHING in the shell: it loads a Windows DLL and
    # reads an integer. This empty line enforces that boundary -- it is called
    # BEFORE the window exists.
    if [ "$prova" = "hyperv" ]; then extra=""; fi
    if [ "$prova" = "app-target" ]; then extra=""; fi
    if [ "$prova" = "app-library" ]; then extra="app-target.c app-shortcut.c -lshell32 -lole32 -luuid -lgdi32"; fi
    if [ "$prova" = "orientation" ]; then extra="log.c archive.c dpi.c config.c variants.c"; fi
    # data.c uses Win32 (tar.exe, GetFileAttributesA, MoveFileExA) and NOW
    # also log.c: dati_sposta_con_riprova (shared with variante_estrai_immagine
    # in main.c, see its comment in shell.h) logs every failed and retried move,
    # unlike the pure functions dati_comando_estrai and dati_cartella_temp.
    # log.c pulls in archive.c, so both must be linked.
    if [ "$prova" = "data" ]; then extra="log.c archive.c"; fi
    # drop.c logs, reads Config, runs adb, and calls the install and copy
    # modules. It does NOT depend on vm.c: state is passed as a parameter so
    # the guard can be tested without the state machine.
    if [ "$prova" = "drop" ]; then extra="log.c archive.c config.c adb.c apk.c file.c variants.c"; fi
    # test-vm.c #includes vm.c to exercise the serial log across two launches;
    # do not link a second copy of the same module.
    modulo="$prova.c"
    if [ "$prova" = "vm" ] || [ "$prova" = "orientation" ]; then modulo=""; fi
    clang -std=c11 -Wall -Werror -o "test-$prova.exe" "test-$prova.c" $modulo $extra
    ./"test-$prova.exe" || esito=1
done
exit $esito
