#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The window server on the host, with clients, surfaces and displays of its own (machine.c).
# Address and undefined sanitizers, with clang and, where it is installed, gcc-14; then fuzzing;
# then what must be quick, without sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/PrivateFrameworks/SkyLight/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$src/server" -I "$src/shared" -I "$here")
warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion
    -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)
# Every allocation of the server goes through testing.c, which can fail it.
wrap=("-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc")
library=("$here/machine.c" "$here/ops.c" "$here/testing.c" "$src/shared/ws_wire.c")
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

fuzz_same() { # the same sessions each time
    build clang fuzz-same "$here/fuzz.c" "${san[@]}" -DPAUSE_PIXELS=2000 -DSTANDALONE
    "$out/fuzz-same" "${FUZZ_SESSIONS:-400}"
}

fuzz_new() { # a few seconds of new ones
    if ! printf 'int LLVMFuzzerTestOneInput(const char *d, long n) { return !d && n; }\n' |
        clang -x c - -fsanitize=fuzzer -o "$out/has-fuzzer" 2>/dev/null; then
        echo "skylight_server: PARTIAL SKIP libFuzzer: not in this clang"
        return 0
    fi
    build clang fuzz-new "$here/fuzz.c" "${san[@]}" -DPAUSE_PIXELS=2000 -fsanitize=fuzzer
    mkdir -p "$out/corpus"
    "$out/fuzz-new" -max_total_time="${FUZZ_SECONDS:-5}" -max_len=4096 -verbosity=0 \
        -artifact_prefix="$out/" "$out/corpus"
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
    echo "skylight_server: PARTIAL SKIP gcc-14: not installed"
fi
start fuzz-same fuzz_same
start fuzz-new fuzz_new
start clang check_with clang

status=0
for part in "${parts[@]}"; do
    wait "${part##*:}" || status=1
    cat "$out/${part%%:*}.log"
done
[ "$status" -eq 0 ] || exit "$status"

# Alone, so that nothing takes the processor from it.
build clang bench "$here/bench.c" -O2
"$out/bench"
grep -h '^skylight_server: .* checks' "$out/clang.log"
