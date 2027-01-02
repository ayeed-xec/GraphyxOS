#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The public functions of CoreGraphics on the host, with the stand-in for the Core Foundation
# runtime (Tests/host/corefoundation): the program of the boot image, check.c, and measured.c, under
# the address and undefined-behaviour sanitizers; measured.c again with the affine functions as on
# arm64; check.c again under the thread sanitizer; then the fuzzer. clang only: gcc has no constant CFStrings. The engine's own suites use both.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

name=coregraphics_api
framework="$root/Frameworks/CoreGraphics"
standin="$root/Tests/host/corefoundation"
warn=(-std=gnu11 -g -O1 -ffp-contract=off -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes -I "$standin/include"
      -I "$framework/include" -I "$framework/src" -I "$root/Tests/images/userland")
sources=("$framework"/src/*/*.c "$standin"/src/*.c)

# library <folder> <flag...>: the objects of CoreGraphics and the stand-in, built side by side.
library() {
    local folder=$1 source job
    local -a jobs=()
    shift
    mkdir -p "$out/$folder"
    for source in "${sources[@]}"; do
        clang "${warn[@]}" "$@" -c "$source" \
            -o "$out/$folder/$(basename "$(dirname "$source")")-$(basename "$source" .c).o" &
        jobs+=("$!")
        if [ "${#jobs[@]}" -ge 8 ]; then
            wait "${jobs[0]}"
            jobs=("${jobs[@]:1}")
        fi
    done
    for job in "${jobs[@]}"; do
        wait "$job"
    done
}

threads=1
if ! printf 'int main(void) { return 0; }\n' |
    clang -x c -fsanitize=thread -o "$out/thread-probe" - >/dev/null 2>&1; then
    if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
        echo "$name: clang must link a ThreadSanitizer runtime here" >&2
        exit 1
    fi
    echo "$name: PARTIAL SKIP tsan: clang links no ThreadSanitizer runtime here"
    threads=0
fi

echo "$name: building with clang, -Werror and the sanitizers"
memory=("-fsanitize=address,undefined" -fno-sanitize-recover=all)
library memory "${memory[@]}"
clang "${warn[@]}" "${memory[@]}" "$root/Tests/images/userland/coregraphics.c" "$out"/memory/*.o \
    -lm -lpthread -o "$out/program"
clang "${warn[@]}" "${memory[@]}" "$here/check.c" "$out"/memory/*.o -lm -lpthread -o "$out/check"
clang "${warn[@]}" "${memory[@]}" "$here/patterns.c" "$out"/memory/*.o -lm -lpthread \
    -o "$out/patterns"
clang "${warn[@]}" "${memory[@]}" "$here/measured.c" "$out"/memory/*.o -lm -lpthread \
    -o "$out/measured"
# The same objects but one.
fused=()
for object in "$out"/memory/*.o; do
    case "$object" in
    */api-CGAffineTransform.o) ;;
    *) fused+=("$object") ;;
    esac
done
clang "${warn[@]}" "${memory[@]}" -DAFFINE_FUSED "$here/measured.c" \
    "$framework/src/api/CGAffineTransform.c" "${fused[@]}" -lm -lpthread -o "$out/measured-fused"
if [ "$threads" = 1 ]; then
    library thread -fsanitize=thread
    clang "${warn[@]}" -fsanitize=thread "$here/check.c" "$out"/thread/*.o -lm -lpthread \
        -o "$out/check-thread"
fi

"$out/program"
"$out/patterns"
"$out/measured" "$out"
echo "$name: with the affine functions of arm64"
"$out/measured-fused" "$out"
if [ "$threads" = 1 ]; then
    echo "$name: under the thread sanitizer"
    "$out/check-thread"
fi

if clang "${warn[@]}" "-fsanitize=fuzzer,address,undefined" -fno-sanitize-recover=all \
    "$here/fuzz.c" "$out"/memory/*.o -lm -lpthread -o "$out/fuzz-libfuzzer" >/dev/null 2>&1; then
    echo "$name: running libFuzzer for 5 seconds"
    "$out/fuzz-libfuzzer" -max_total_time=5 -max_len=1024 -timeout=10 -artifact_prefix="$out/" \
        >"$out/fuzz.txt" 2>&1 || {
        cat "$out/fuzz.txt"
        exit 1
    }
else
    echo "$name: libFuzzer unavailable"
fi
# Always, so that every machine has tried the same inputs.
echo "$name: running the standalone loop"
clang "${warn[@]}" "${memory[@]}" -DFUZZ_STANDALONE "$here/fuzz.c" "$out"/memory/*.o \
    -lm -lpthread -o "$out/fuzz"
"$out/fuzz"

"$out/check"
