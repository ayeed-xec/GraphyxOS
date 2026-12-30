#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host tests and fuzzer for the window scene, with address and undefined sanitizers,
# clang plus gcc-14 where installed.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
srv="$root/PrivateFrameworks/SkyLight/src/server"
shared="$root/PrivateFrameworks/SkyLight/src/shared"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
      -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)
inc=(-I "$srv" -I "$shared")

clang_bin="${CLANG:-clang}"

"$clang_bin" "${warn[@]}" "${san[@]}" "${inc[@]}" \
    "$here/check.c" -o "$out/check-clang"

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
    have_gcc14=1
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" "$here/check.c" -o "$out/check-gcc"
else
    echo "skylight_scene: PARTIAL SKIP gcc-14: not installed"
fi

if "$clang_bin" "${warn[@]}" "${san[@]}" -fsanitize=fuzzer "${inc[@]}" \
    -c "$here/fuzz.c" -o "$out/fuzz-libfuzzer.o" 2>/dev/null &&
    "$clang_bin" "${san[@]}" -fsanitize=fuzzer "$out/fuzz-libfuzzer.o" \
        -o "$out/fuzz-libfuzzer" 2>/dev/null; then
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=512 >/dev/null
else
    "$clang_bin" "${warn[@]}" "${san[@]}" -DSKYLIGHT_FUZZ_STANDALONE "${inc[@]}" \
        "$here/fuzz.c" -o "$out/fuzz"
    "$out/fuzz"
fi

echo "skylight_scene: building and running the benchmark"
bench_flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
             -Wstrict-prototypes -Wmissing-prototypes)
"$clang_bin" "${bench_flags[@]}" "${inc[@]}" "$here/bench.c" -o "$out/bench"
"$out/bench"

"$out/check-clang"
if [ "$have_gcc14" -eq 1 ]; then
    "$out/check-gcc"
fi
