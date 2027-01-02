#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-20: SkyLight's Mach transport on a host without Mach, against a model of the kernel's ports
# (kernel.c). Address and undefined sanitizers, with clang and, where it is installed, gcc-14; then
# fuzzing.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/PrivateFrameworks/SkyLight/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

testing="$here/../skylight_server"
inc=(-isystem "$here/include" -I "$src/transport" -I "$src/client" -I "$src/server"
    -I "$src/shared" -I "$testing" -I "$here" -I "$root/Frameworks/IOSurface/src"
    -I "$root/Kernel/Extensions/IOSurface-kext/include")
warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion
    -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)
# testing.c needs the allocations to go through it.
wrap=("-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc")
library=("$here/kernel.c" "$testing/testing.c" "$src/client/ws_client.c" "$src/shared/ws_wire.c")
for part in message memory iosurface server client; do
    library+=("$src/transport/ws_port_$part.c")
done
for part in server screen scene book cover router pacer region composite shadow; do
    library+=("$src/server/ws_$part.c")
done

build() { # <compiler> <output> <source> <flags>...
    local compiler="$1" output="$2" source="$3"
    shift 3
    "$compiler" "${warn[@]}" "$@" "${inc[@]}" "$source" "${library[@]}" "${wrap[@]}" -lm \
        -o "$out/$output"
}

check_with() { # <compiler>
    build "$1" "check-$1" "$here/check.c" "${san[@]}"
    "$out/check-$1"
}

# The parts do not depend on each other and run at the same time.
parts=()
start() { # <name> <command>...
    local name="$1"
    shift
    ("$@") >"$out/$name.log" 2>&1 &
    parts+=("$name:$!")
}
if command -v gcc-14 >/dev/null 2>&1; then
    start gnu check_with gcc-14
else
    echo "skylight_transport: PARTIAL SKIP gcc-14: not installed"
fi
start clang check_with clang

status=0
for part in "${parts[@]}"; do
    wait "${part##*:}" || status=1
    cat "$out/${part%%:*}.log"
done
exit "$status"
