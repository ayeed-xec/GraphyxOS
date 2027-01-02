#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-22: the displays of a window server over devices that the test plays. Address and undefined
# sanitizers, with clang and, where it is installed, gcc-14.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../../PrivateFrameworks/SkyLight/src"
testing="$here/../skylight_server"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

library=("$testing/testing.c" "$testing/machine.c" "$testing/ops.c" "$src/shared/ws_wire.c"
    "$src/transport/ws_port_displays.c")
for part in server screen scene book cover router pacer region composite shadow swap; do
    library+=("$src/server/ws_$part.c")
done

check_with() { # <compiler>
    "$1" -std=c11 -g -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -Wmissing-prototypes -O2 \
        "-fsanitize=address,undefined" -fno-sanitize-recover=all \
        -isystem "$here/../skylight_transport/include" -I "$src/transport" -I "$src/server" \
        -I "$src/shared" -I "$testing" "$here/check.c" "${library[@]}" \
        "-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc" -lm -o "$out/check-$1"
    "$out/check-$1"
}

# Both at the same time.
gnu=
if command -v gcc-14 >/dev/null 2>&1; then
    check_with gcc-14 &
    gnu=$!
else
    echo "skylight_displays: PARTIAL SKIP gcc-14: not installed"
fi
check_with clang
[ -z "$gnu" ] || wait "$gnu"
