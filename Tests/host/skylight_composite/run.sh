#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host tests and benchmark for the software compositor, against a slow pixel-by-pixel
# model written from ws_composite.h. Builds with clang and, when installed, gcc-14,
# with address and undefined sanitizers; runs the benchmark and the fuzzer; the check
# summary is printed last.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
srv="$root/PrivateFrameworks/SkyLight/src/server"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out/clang" "$out/gcc14" "$out/bench" "$out/fuzz"

warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
      -Wstrict-prototypes -Wmissing-prototypes)
san=("-fsanitize=address,undefined" -fno-sanitize-recover=all)
bench_flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
             -Wstrict-prototypes -Wmissing-prototypes)
rename=(-Drealloc=ws_test_realloc -Dmalloc=ws_test_malloc)
# The switch to the plain kernels is only in the objects of this suite.
hooks=('-DWS_WORK(n)=ws_test_work(n)' -DWS_COMPOSITE_TEST)

clang_bin="${CLANG:-clang}"

# Compile the compositor and region with realloc renamed so the test can fail
# allocations on purpose.
compile_lib() {
    local cc="$1" dir="$2"
    "$cc" "${warn[@]}" "${san[@]}" "${rename[@]}" -DWS_COMPOSITE_TEST -I"$srv" \
        -c "$srv/ws_composite.c" -o "$dir/ws_composite.o"
    "$cc" "${warn[@]}" "${san[@]}" "${rename[@]}" "${hooks[@]}" -I"$srv" \
        -c "$srv/ws_composite.c" -o "$dir/ws_composite_hooked.o"
    "$cc" "${warn[@]}" "${san[@]}" "${rename[@]}" -I"$srv" -c "$srv/ws_region.c" \
        -o "$dir/ws_region.o"
    "$cc" "${warn[@]}" "${san[@]}" "${rename[@]}" -I"$srv" -c "$srv/ws_cover.c" \
        -o "$dir/ws_cover.o"
}

"$clang_bin" "${bench_flags[@]}" -I"$srv" "$here/bench.c" "$srv/ws_composite.c" \
    "$srv/ws_region.c" "$srv/ws_cover.c" -o "$out/bench/bench"
"$out/bench/bench"

compile_lib "$clang_bin" "$out/clang"
"$clang_bin" "${warn[@]}" "${san[@]}" -I"$srv" -c "$here/check.c" \
    -o "$out/clang/check.o"
"$clang_bin" "${san[@]}" "$out/clang/check.o" "$out/clang/ws_composite_hooked.o" \
    "$out/clang/ws_region.o" "$out/clang/ws_cover.o" -o "$out/clang/check"

if command -v gcc-14 >/dev/null 2>&1; then
    compile_lib gcc-14 "$out/gcc14"
    gcc-14 "${warn[@]}" "${san[@]}" -I"$srv" -c "$here/check.c" -o "$out/gcc14/check.o"
    gcc-14 "${san[@]}" "$out/gcc14/check.o" "$out/gcc14/ws_composite_hooked.o" \
        "$out/gcc14/ws_region.o" "$out/gcc14/ws_cover.o" -o "$out/gcc14/check"
    "$out/gcc14/check"
else
    printf '%s\n' "skylight_composite: PARTIAL SKIP gcc-14: not installed"
fi

if "$clang_bin" "${warn[@]}" "${san[@]}" -fsanitize=fuzzer -DWS_LIBFUZZER -I"$srv" \
    -c "$here/check.c" -o "$out/fuzz/check.o" 2>"$out/fuzz/build.log" &&
    "$clang_bin" "${san[@]}" -fsanitize=fuzzer "$out/fuzz/check.o" \
        "$out/clang/ws_composite.o" "$out/clang/ws_region.o" "$out/clang/ws_cover.o" -o "$out/fuzz/fuzzer" \
        2>>"$out/fuzz/build.log"; then
    "$out/fuzz/fuzzer" -max_total_time=2 -seed=1 >"$out/fuzz/run.log" 2>&1
else
    "$clang_bin" "${warn[@]}" "${san[@]}" -DWS_FUZZ_STANDALONE -I"$srv" \
        -c "$here/check.c" -o "$out/fuzz/loop.o"
    "$clang_bin" "${san[@]}" "$out/fuzz/loop.o" "$out/clang/ws_composite.o" \
        "$out/clang/ws_region.o" "$out/clang/ws_cover.o" -o "$out/fuzz/loop"
    "$out/fuzz/loop" >"$out/fuzz/run.log" 2>&1
fi

"$out/clang/check"
