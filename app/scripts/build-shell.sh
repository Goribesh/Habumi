#!/bin/bash
# app/scripts/build-shell.sh -- compiles Habumi.exe.
#
# Run in MSYS2 CLANGARM64 with an absolute path:
#   MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <project-root>/app/scripts/build-shell.sh"
#
# -mwindows: no console window on startup. The shell has its own window, so a
# flashing console behind it would only cause confusion.
set -euo pipefail
cd "$(dirname "$0")/../shell"

# -lws2_32 is for Winsock, required by the shared clipboard channel
# (clipboard.c). Without it, linking fails with unresolved symbols --
# socket, bind, select -- without naming the library.
#
# -lwinhttp and -lbcrypt are for download.c: networking (including HTTPS and
# certificate verification) and the SHA-256 hash of downloaded images. Both are
# built into Windows (no new dependencies to install), but must be linked
# explicitly like ws2_32, or linking fails on WinHttp*/BCrypt* symbols instead
# of naming the library.
#
# KEEP THIS LIST IN SYNC BY HAND -- the unit tests will not catch omissions.
# test-shell.sh compiles one suite at a time and each suite declares its own
# modules, so every suite can pass while the PRODUCT fails to link. That
# happened on 2026-08-08 when adding variants.c (called by config.c): thirteen
# green suites and this command failing on:
#     ld.lld: error: undefined symbol: var_da_testo
# Whenever you add a module to the shell, add it here and run THIS command in
# addition to the tests.
clang -std=c11 -Wall -Werror -O2 -mwindows \
      -o ../../runtime/bin/Habumi.exe \
      main.c window.c vm.c commands.c adb.c config.c log.c pipe.c dpi.c apk.c \
      file.c drop.c archive.c clipboard.c clipboard-frame.c variants.c \
      data.c download.c hyperv.c session.c config-edit.c config-save.c settings.c fullscreen.c screenshot.c app-target.c app-shortcut.c app-library.c file-export.c orientation.c ../release/data-job.c \
      -luser32 -lgdi32 -lcomctl32 -lshell32 -lws2_32 -lwinhttp -lbcrypt -ladvapi32 -lole32 -luuid -lwindowscodecs -lcomdlg32

echo "done: runtime/bin/Habumi.exe"
