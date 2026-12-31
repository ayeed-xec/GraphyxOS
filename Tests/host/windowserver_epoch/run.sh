#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-24: the window server's epoch file. Address and undefined sanitizers, with clang and, where it
# is installed, gcc-14.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../../Services/WindowServer/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

wrap="-Wl"
for name in openat read write fsync fchmod fstat unlinkat renameat; do
    wrap+=",--wrap=$name"
done

check_with() { # <compiler>
    # Fortified, a read would not come through its wrapper.
    "$1" -std=c11 -D_GNU_SOURCE -U_FORTIFY_SOURCE -g -Wall -Wextra -Werror -Wshadow -Wconversion \
        -Wno-sign-conversion -Wstrict-prototypes -Wmissing-prototypes -O1 \
        "-fsanitize=address,undefined" -fno-sanitize-recover=all -I "$src" "$here/check.c" \
        "$src/epoch.c" "$wrap" -o "$out/check-$1"
    "$out/check-$1"
}

if command -v gcc-14 >/dev/null 2>&1; then
    check_with gcc-14
else
    echo "windowserver_epoch: PARTIAL SKIP gcc-14: not installed"
fi
check_with clang
