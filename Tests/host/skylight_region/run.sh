# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test for ws_region: set operations against a bitmap, limits, growth and
# failed allocation, under clang and gcc-14 with the address and undefined
# sanitizers, then the fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
server="$root/PrivateFrameworks/SkyLight/src/server"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$server")
sources=("$here/check.c")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

summary=
echo "skylight_region: building with clang -Werror, ASan+UBSan"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check" "${sources[@]}"
check_text=$("$out/check")
printf '%s\n' "$check_text"
summary=$(printf '%s\n' "$check_text" | tail -n 1)

if command -v gcc-14 >/dev/null 2>&1; then
    echo "skylight_region: building with gcc-14 -Werror, ASan+UBSan"
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "${sources[@]}"
    check_text=$("$out/check-gcc")
    printf '%s\n' "$check_text"
    summary=$(printf '%s\n' "$check_text" | tail -n 1)
else
    echo "skylight_region: PARTIAL SKIP gcc-14: not installed"
fi

echo "skylight_region: building the fuzzer"
if clang "${warn[@]}" "${inc[@]}" -DREGION_FUZZ -fsanitize=fuzzer,address,undefined \
    -fno-sanitize-recover=all -o "$out/fuzz-libfuzzer" "${sources[@]}" >/dev/null 2>&1; then
    echo "skylight_region: running libFuzzer for 3 seconds"
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=128 >/dev/null
else
    echo "skylight_region: libFuzzer unavailable; running the standalone loop"
    clang "${warn[@]}" "${san[@]}" -DREGION_FUZZ_STANDALONE "${inc[@]}" \
        -o "$out/fuzz" "${sources[@]}"
    "$out/fuzz"
fi

echo "skylight_region: building and running the benchmark"
bench_flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
             -Wstrict-prototypes -Wmissing-prototypes)
clang "${bench_flags[@]}" "${inc[@]}" "$here/bench.c" "$server/ws_region.c" -o "$out/bench"
"$out/bench"

printf '%s\n' "$summary"
