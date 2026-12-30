#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host tests and fuzzer for the input router, with address and undefined sanitizers,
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
# The library object renames its allocators so the test can fail them on purpose.
rename=(-Dmalloc=ws_test_malloc -Dcalloc=ws_test_calloc -Drealloc=ws_test_realloc)

inc=(-I "$srv" -I "$shared")

clang_bin="${CLANG:-clang}"

"$clang_bin" "${warn[@]}" "${san[@]}" "${rename[@]}" "${inc[@]}" \
    -c "$srv/ws_router.c" -o "$out/ws_router.o"
"$clang_bin" "${warn[@]}" "${san[@]}" "${rename[@]}" "${inc[@]}" \
    '-DWS_WORK(n)=ws_test_work(n)' -c "$srv/ws_router.c" -o "$out/ws_router_hooked.o"
"$clang_bin" "${warn[@]}" "${san[@]}" "${inc[@]}" \
    -c "$here/check.c" -o "$out/check.o"
"$clang_bin" "${san[@]}" "$out/check.o" "$out/ws_router_hooked.o" -o "$out/check-clang"

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
    have_gcc14=1
    gcc-14 "${warn[@]}" "${san[@]}" "${rename[@]}" "${inc[@]}" \
        -c "$srv/ws_router.c" -o "$out/ws_router-gcc.o"
    gcc-14 "${warn[@]}" "${san[@]}" "${rename[@]}" "${inc[@]}" \
        '-DWS_WORK(n)=ws_test_work(n)' -c "$srv/ws_router.c" -o "$out/ws_router-gcc-hooked.o"
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -c "$here/check.c" -o "$out/check-gcc.o"
    gcc-14 "${san[@]}" "$out/check-gcc.o" "$out/ws_router-gcc-hooked.o" -o "$out/check-gcc"
else
    echo "skylight_router: PARTIAL SKIP gcc-14: not installed"
fi

if "$clang_bin" "${warn[@]}" "${san[@]}" -fsanitize=fuzzer "${inc[@]}" \
    -c "$here/fuzz.c" -o "$out/fuzz-libfuzzer.o" 2>/dev/null &&
    "$clang_bin" "${san[@]}" -fsanitize=fuzzer "$out/fuzz-libfuzzer.o" "$out/ws_router.o" \
        -o "$out/fuzz-libfuzzer" 2>/dev/null; then
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=512 >/dev/null
else
    "$clang_bin" "${warn[@]}" "${san[@]}" -DSKYLIGHT_FUZZ_STANDALONE "${inc[@]}" \
        "$here/fuzz.c" "$srv/ws_router.c" -o "$out/fuzz"
    "$out/fuzz"
fi

echo "skylight_router: building and running the benchmark"
bench_flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
             -Wstrict-prototypes -Wmissing-prototypes)
"$clang_bin" "${bench_flags[@]}" "${inc[@]}" "$here/bench.c" "$srv/ws_router.c" \
    -o "$out/bench"
"$out/bench"

"$out/check-clang"
if [ "$have_gcc14" -eq 1 ]; then
    "$out/check-gcc"
fi
