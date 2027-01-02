# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test for CoreGraphics's blending of spans under clang and gcc-14 with the
# address and undefined sanitizers, then the fuzzer and the benchmark.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
blend="$root/Frameworks/CoreGraphics/src/blend"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

name=coregraphics_blend
engine=("$blend/blend.c" "$blend/choose.c" "$blend/sse2.c" "$blend/avx2.c" "$blend/neon.c")
warn=(-std=c11 -g -ffp-contract=off -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes -I "$blend")
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)

compilers=(clang)
if command -v gcc-14 >/dev/null 2>&1; then
    compilers+=(gcc-14)
else
    echo "$name: PARTIAL SKIP gcc-14: not installed"
fi

echo "$name: building and running with ${compilers[*]}, -Werror, ASan+UBSan"
jobs=()
for compiler in "${compilers[@]}"; do
    {
        "$compiler" "${warn[@]}" "${san[@]}" -D_POSIX_C_SOURCE=200809L -o "$out/check-$compiler" \
            "$here/check.c" "${engine[@]}" -lm
        "$out/check-$compiler" >"$out/check-$compiler.txt"
    } &
    jobs+=("$!")
done
for job in "${jobs[@]}"; do
    wait "$job"
done
summary=
for compiler in "${compilers[@]}"; do
    echo "$compiler:"
    cat "$out/check-$compiler.txt"
    summary=$(tail -n 1 "$out/check-$compiler.txt")
done

if clang "${warn[@]}" -O1 "-fsanitize=fuzzer,address,undefined" -fno-sanitize-recover=all \
    -o "$out/fuzz-libfuzzer" "$here/fuzz.c" "${engine[@]}" -lm >/dev/null 2>&1; then
    echo "$name: running libFuzzer for 3 seconds"
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=256 -artifact_prefix="$out/" \
        >"$out/fuzz.txt" 2>&1 || {
        cat "$out/fuzz.txt"
        exit 1
    }
else
    echo "$name: libFuzzer unavailable"
fi
# Always, so that every machine has tried the same inputs.
echo "$name: running the standalone loop"
clang "${warn[@]}" "${san[@]}" -DFUZZ_STANDALONE -o "$out/fuzz" "$here/fuzz.c" \
    "${engine[@]}" -lm
"$out/fuzz"

echo "$name: building and running the benchmark"
clang "${warn[@]}" -O2 -o "$out/bench" "$here/bench.c" "${engine[@]}" -lm
"$out/bench"

printf '%s\n' "$summary"
