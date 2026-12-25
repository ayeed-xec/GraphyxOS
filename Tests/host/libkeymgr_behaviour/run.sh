#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libkeymgr_behaviour.XXXXXX")}
mkdir -p "$dir"
flags=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -Wconversion)

clang "${flags[@]}" -o "$dir/check" "$here/check.c" -lpthread
"$dir/check" "$here/expected.txt" ""

if ! printf 'int main(void) { return 0; }\n' |
    clang -x c -fsanitize=thread -o "$dir/tsan-probe" - >/dev/null 2>&1; then
    if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
        echo "libkeymgr_behaviour: clang must link a ThreadSanitizer runtime here" >&2
        exit 1
    fi
    echo "libkeymgr_behaviour: PARTIAL SKIP tsan: clang links no ThreadSanitizer runtime here"
    exit 0
fi
clang "${flags[@]}" -fsanitize=thread -o "$dir/check-tsan" "$here/check.c" -lpthread
TSAN_OPTIONS=halt_on_error=1 "$dir/check-tsan" "$here/expected.txt" " tsan"
