#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-21: who uses a surface, and what follows from it. Address and undefined
# sanitizers, with clang and, where it is installed, gcc-14.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../../Kernel/Extensions/IOSurface-kext/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

check_with() { # <compiler>
    "$1" -std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -O1 "-fsanitize=address,undefined" \
        -fno-sanitize-recover=all -I "$src" "$here/check.c" "$src/surface_state.c" -o "$out/check-$1"
    "$out/check-$1"
}

if command -v gcc-14 >/dev/null 2>&1; then
    check_with gcc-14
else
    echo "iosurface_state: PARTIAL SKIP gcc-14: not installed"
fi
check_with clang
