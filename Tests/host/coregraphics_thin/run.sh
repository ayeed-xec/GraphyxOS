# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test for the strokes up to one pixel wide of CoreGraphics: the bytes of macOS, the rule done
# slowly, clip boxes, far coordinates, memory, under clang and gcc-14 with the address and
# undefined sanitizers, then the fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
source="$root/Frameworks/CoreGraphics/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$source")
files=("$here/check.c" "$source/raster/raster.c")
warn=(-std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
      -Wstrict-prototypes -Wmissing-prototypes -ffp-contract=off)
san=(-g -O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)

echo "coregraphics_thin: building with clang and gcc-14 -Werror, ASan+UBSan, and the fuzzer"
checks=(clang)
gcc_build=
if command -v gcc-14 >/dev/null 2>&1; then
    checks+=(second)
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" "${files[@]}" -lm -o "$out/check-second" &
    gcc_build=$!
else
    echo "coregraphics_thin: PARTIAL SKIP gcc-14: not installed"
fi
clang "${warn[@]}" "${san[@]}" "${inc[@]}" "${files[@]}" -lm -o "$out/check-clang" &
clang_build=$!
# The module by itself, as the framework builds it.
clang "${warn[@]}" -O2 "${inc[@]}" -c "$source/raster/thin.c" -o "$out/thin.o"
fuzzer="$out/fuzz-libfuzzer"
if ! clang "${warn[@]}" "${san[@]}" "${inc[@]}" -DTHIN_FUZZ -fsanitize=fuzzer \
    -Wno-unused-function "${files[@]}" -lm -o "$fuzzer" >/dev/null 2>&1; then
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
    echo "coregraphics_thin: running libFuzzer for 3 seconds"
    "$fuzzer" -max_total_time=3 -max_len=256 -artifact_prefix="$out/" >"$out/fuzz.log" 2>&1 || {
        tail -n 40 "$out/fuzz.log"
        exit 1
    }
else
    echo "coregraphics_thin: libFuzzer unavailable"
fi
# Always, so that every machine has tried the same inputs.
echo "coregraphics_thin: running the standalone loop"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -DTHIN_FUZZ_STANDALONE -Wno-unused-function \
    "${files[@]}" -lm -o "$out/fuzz"
"$out/fuzz"

printf '%s\n' "$summary"
