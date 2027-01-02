#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-11: both halves joined, two programs that play a script (programs.c, script.c) and the
# real server in the machine of skylight_server (wires.c). The server dies, or a connection breaks,
# before each message.
# Then restarts where the programs come back in any order, and keep the order of their windows.
# Then fuzzing: two programs that do anything, with failures of every kind.
# Address and undefined sanitizers, with clang and, where it is installed, gcc-14; then the
# budgets of Docs/design/WINDOWSERVER.md, without sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/PrivateFrameworks/SkyLight/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

machine="$here/../skylight_server"
inc=(-I "$src/client" -I "$src/server" -I "$src/shared" -I "$machine" -I "$here")
warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion
    -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)
# machine.c needs the allocations to go through testing.c.
wrap=("-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc")
library=("$machine/machine.c" "$machine/ops.c" "$machine/testing.c"
    "$src/client/ws_client.c" "$src/shared/ws_wire.c")
for part in server screen scene book cover router pacer region composite shadow; do
    library+=("$src/server/ws_$part.c")
done

programs=("$here/programs.c" "$here/wires.c")

build() { # <compiler> <output> <source> <flags>...
    local compiler="$1" output="$2" source="$3"
    shift 3
    "$compiler" "${warn[@]}" "$@" "${inc[@]}" "$source" "${library[@]}" "${wrap[@]}" -lm \
        -o "$out/$output"
}

check_with() { # <compiler>
    build "$1" "check-$1" "$here/check.c" "${san[@]}" "${programs[@]}" "$here/script.c"
    "$out/check-$1"
}

fuzz() { # <first session>, the same sessions each time
    build clang "fuzz-$1" "$here/fuzz.c" "${san[@]}" -DPAUSE_PIXELS=2000
    "$out/fuzz-$1" "${FUZZ_SESSIONS:-2000}" "$1"
}

restart() {
    build clang restart "$here/restart.c" "${san[@]}" "${programs[@]}"
    "$out/restart"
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
    echo "skylight_joined: PARTIAL SKIP gcc-14: not installed"
fi
start clang check_with clang
start restart restart
start fuzz-1 fuzz 1
start fuzz-2 fuzz 1000001

status=0
for part in "${parts[@]}"; do
    wait "${part##*:}" || status=1
    cat "$out/${part%%:*}.log"
done
[ "$status" -eq 0 ] || exit "$status"

# Alone, so that nothing takes the processor from it.
build clang bench "$here/bench.c" -O2 "${programs[@]}"
"$out/bench"
grep -h '^skylight_joined: .* checks' "$out/clang.log"
