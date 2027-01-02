# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test for CoreGraphics's colour spaces and conversions under clang and gcc-14
# with the address and undefined sanitizers, then the fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
color="$root/Frameworks/CoreGraphics/src/color"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

name=coregraphics_color
engine=("$color/convert.c" "$color/spaces.c")
warn=(-std=c11 -g -O1 -ffp-contract=off -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes -I "$color")
san=("-fsanitize=address,undefined" -fno-sanitize-recover=all)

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
        "$compiler" "${warn[@]}" "${san[@]}" -o "$out/check-$compiler" "$here/check.c" "${engine[@]}" -lm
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

if clang "${warn[@]}" "-fsanitize=fuzzer,address,undefined" -fno-sanitize-recover=all \
    -o "$out/fuzz-libfuzzer" "$here/fuzz.c" "${engine[@]}" -lm >/dev/null 2>&1; then
    echo "$name: running libFuzzer for 3 seconds"
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=64 -artifact_prefix="$out/" \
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

printf '%s\n' "$summary"
