# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test for the rasteriser and the clip of CoreGraphics: the bytes of macOS, exact areas,
# a clip of one byte a pixel, shared edges, memory, under clang and gcc-14 with the address and
# undefined sanitizers, then the fuzzer and the benchmark.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
source="$root/Frameworks/CoreGraphics/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$source")
warn=(-std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
      -Wstrict-prototypes -Wmissing-prototypes -ffp-contract=off)
san=(-g -O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)

echo "coregraphics_raster: building with clang and gcc-14 -Werror, ASan+UBSan, and the fuzzer"
checks=(clang)
gcc_build=
if command -v gcc-14 >/dev/null 2>&1; then
    checks+=(second)
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" "$here/check.c" -lm -o "$out/check-second" &
    gcc_build=$!
else
    echo "coregraphics_raster: PARTIAL SKIP gcc-14: not installed"
fi
clang "${warn[@]}" "${san[@]}" "${inc[@]}" "$here/check.c" -lm -o "$out/check-clang" &
clang_build=$!
# The module by itself, as the framework builds it.
for module in raster clip; do
    clang "${warn[@]}" -O2 "${inc[@]}" -c "$source/raster/$module.c" -o "$out/$module.o"
done
fuzzer="$out/fuzz-libfuzzer"
if ! clang "${warn[@]}" "${san[@]}" "${inc[@]}" -DRASTER_FUZZ -fsanitize=fuzzer \
    -Wno-unused-function "$here/check.c" -lm -o "$fuzzer" >/dev/null 2>&1; then
    fuzzer=
fi
wait "$clang_build"
if [ -n "$gcc_build" ]; then
    wait "$gcc_build"
fi

summary=
for check in "${checks[@]}"; do
    check_text=$("$out/check-$check")
    printf '%s\n' "$check_text"
    summary=$(printf '%s\n' "$check_text" | tail -n 1)
done

if [ -n "$fuzzer" ]; then
    echo "coregraphics_raster: running libFuzzer for 3 seconds"
    "$fuzzer" -max_total_time=3 -max_len=256 -artifact_prefix="$out/" >"$out/fuzz.log" 2>&1 || {
        tail -n 40 "$out/fuzz.log"
        exit 1
    }
else
    echo "coregraphics_raster: libFuzzer unavailable"
fi
# Always, so that every machine has tried the same inputs.
echo "coregraphics_raster: running the standalone loop"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -DRASTER_FUZZ_STANDALONE -Wno-unused-function \
    "$here/check.c" -lm -o "$out/fuzz"
"$out/fuzz"

echo "coregraphics_raster: building and running the benchmark"
clang -std=gnu11 "${warn[@]:1}" -O2 "${inc[@]}" "$here/bench.c" "$source/raster/raster.c" \
    "$source/raster/clip.c" -lm -o "$out/bench"
"$out/bench"

printf '%s\n' "$summary"
