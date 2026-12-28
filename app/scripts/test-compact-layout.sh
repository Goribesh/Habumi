#!/bin/bash
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
clang_bin="${CLANG:-clang}"
if [ -n "${HABUMI_COMPACT_TEST_OUT:-}" ]; then
    output="$HABUMI_COMPACT_TEST_OUT"
    mkdir -p "$output"
    cleanup=0
else
    output="$(mktemp -d)"
    cleanup=1
fi
if [ "$cleanup" -eq 1 ]; then
    trap 'rm -rf "$output"' EXIT
fi

"$clang_bin" -std=c11 -Wall -Werror -I "$root/app/shell" \
    -o "$output/test-compact-layout" \
    "$root/app/shell/test-compact-layout.c"
"$output/test-compact-layout"
