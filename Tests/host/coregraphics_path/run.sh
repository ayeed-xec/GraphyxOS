# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash disable=SC2054 # the commas belong to the sanitizer options
#
# Host test for CoreGraphics's path module: the check program under clang and gcc-14
# with the address and undefined sanitizers, then the fuzzer and the benchmark.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
engine="$root/Frameworks/CoreGraphics/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

sources=()
for name in path path_query path_flatten path_dash path_stroke; do
    sources+=("$engine/path/$name.c")
done
warn=(-std=c11 -ffp-contract=off -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
      -Wstrict-prototypes -Wmissing-prototypes -I "$engine")
san=(-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all)
# The module's allocations go through the check program, which can make them fail.
hook=(-Drealloc=path_test_realloc -Dfree=path_test_free)

# build_check <compiler> <folder>: every object in parallel, then the program.
build_check() {
    local compiler="$1" dir="$out/$2" file object pids=() objects=()
    mkdir -p "$dir"
    for file in "${sources[@]}"; do
        object="$dir/$(basename "$file" .c).o"
        objects+=("$object")
        "$compiler" "${warn[@]}" "${san[@]}" "${hook[@]}" -c "$file" -o "$object" &
        pids+=($!)
    done
    "$compiler" "${warn[@]}" "${san[@]}" -c "$here/check.c" -o "$dir/check.o" &
    pids+=($!)
    for file in "${pids[@]}"; do
        wait "$file"
    done
    "$compiler" "${san[@]}" "$dir/check.o" "${objects[@]}" -lm -o "$dir/check"
}

echo "coregraphics_path: building and running with clang -Werror, ASan+UBSan"
build_check clang clang
summary=$("$out/clang/check" | tee "$out/clang/log" | tail -n 1)
printf '%s\n' "$summary"

if command -v gcc-14 >/dev/null 2>&1; then
    echo "coregraphics_path: building and running with gcc-14 -Werror, ASan+UBSan"
    build_check gcc-14 second
    summary=$("$out/second/check" | tee "$out/second/log" | tail -n 1)
    printf '%s\n' "$summary"
else
    echo "coregraphics_path: PARTIAL SKIP gcc-14: not installed"
fi

echo "coregraphics_path: building the fuzzer"
if clang "${warn[@]}" -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
    -o "$out/fuzz-libfuzzer" "$here/fuzz.c" "${sources[@]}" -lm >/dev/null 2>&1; then
    echo "coregraphics_path: running libFuzzer for 3 seconds"
    # From long inputs at once: a short one holds no path. A failure is kept in the folder.
    if ! (cd "$out" && ./fuzz-libfuzzer -max_total_time=3 -max_len=400 -len_control=0 \
        -timeout=10 >fuzz.log 2>&1); then
        tail -n 40 "$out/fuzz.log"
        exit 1
    fi
else
    echo "coregraphics_path: libFuzzer unavailable"
fi
# Always, so that every machine has tried the same inputs.
echo "coregraphics_path: running the standalone loop"
clang "${warn[@]}" "${san[@]}" -DFUZZ_STANDALONE -o "$out/fuzz" "$here/fuzz.c" \
    "${sources[@]}" -lm
"$out/fuzz"

echo "coregraphics_path: building and running the benchmark"
clang "${warn[@]}" -O2 -o "$out/bench" "$here/bench.c" "${sources[@]}" -lm
"$out/bench"

printf '%s\n' "$summary"
