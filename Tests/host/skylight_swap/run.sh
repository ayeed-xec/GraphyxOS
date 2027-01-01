#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-22: the buffers of a display, against a model of the device and the server. Address and
# undefined sanitizers, with clang and, where it is installed, gcc-14.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../../PrivateFrameworks/SkyLight/src"
testing="$here/../skylight_server"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

check_with() { # <compiler>
    "$1" -std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes \
        -Wmissing-prototypes -O2 "-fsanitize=address,undefined" -fno-sanitize-recover=all \
        -I "$src/server" -I "$testing" "$here/check.c" "$testing/testing.c" \
        "$src/server/ws_swap.c" "-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc" \
        -o "$out/check-$1"
    "$out/check-$1"
}

# Both at the same time.
gnu=
if command -v gcc-14 >/dev/null 2>&1; then
    check_with gcc-14 &
    gnu=$!
else
    echo "skylight_swap: PARTIAL SKIP gcc-14: not installed"
fi
check_with clang
[ -z "$gnu" ] || wait "$gnu"
