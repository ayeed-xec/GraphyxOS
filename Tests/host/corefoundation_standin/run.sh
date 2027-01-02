#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test for the stand-in of the Core Foundation runtime (Tests/host/corefoundation):
# documented behaviour of every function it has, threads, and its own aborts. Built with clang and
# gcc-14 under the address and undefined sanitizers, with clang under the thread sanitizer, and plain;
# then the fuzzer. On macOS the same checks also run against the real framework.
set -euo pipefail

name=corefoundation_standin
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
standin="$here/../corefoundation"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=c11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
      -Wstrict-prototypes -Wmissing-prototypes)
san=("-fsanitize=address,undefined" -fno-sanitize-recover=all)
common=(-I "$standin/include" -pthread)
runtime=("$standin"/src/*.c)
link=(-lm)

# build <output> <compiler> [flags...]: check.c with the stand-in.
build() {
    local output=$1
    shift
    "$@" "${warn[@]}" "${common[@]}" "$here/check.c" "${runtime[@]}" "${link[@]}" -o "$out/$output"
}

# CFCGTypes.h comes from a patch, so the stand-in has its own; its definitions must be the patch's.
# definitions <file> [<prefix>]: of the lines that start with the prefix, without it, those from
# the guard to its end.
definitions() {
    local line prefix="${2:-}" inside=0
    while IFS= read -r line; do
        case "$line" in
        "$prefix"*) line=${line#"$prefix"} ;;
        *) continue ;;
        esac
        case "$line" in "#ifndef CFCGTYPES_DEFINED"*) inside=1 ;; esac
        if [ "$inside" = 1 ]; then
            printf '%s\n' "$line"
            case "$line" in "#endif"*) inside=0 ;; esac
        fi
    done <"$1"
}
patched=$(definitions "$root/Manifests/CoreFoundation/patches/0013-geometry-types.patch" "+")
ours=$(definitions "$standin/include/CoreFoundation/CFCGTypes.h")
if [ -z "$patched" ] || [ "$patched" != "$ours" ]; then
    echo "$name: CFCGTypes.h is not as in 0013-geometry-types.patch" >&2
    exit 1
fi

second=1
if ! command -v gcc-14 >/dev/null 2>&1; then
    echo "$name: PARTIAL SKIP gcc-14: not installed"
    second=0
fi
thread=1
if ! echo 'int main(void) { return 0; }' |
    clang -x c -fsanitize=thread -o "$out/thread-probe" - >/dev/null 2>&1; then
    if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
        echo "$name: clang must link a ThreadSanitizer runtime here" >&2
        exit 1
    fi
    echo "$name: PARTIAL SKIP thread sanitizer: clang cannot link it here"
    thread=0
fi

echo "$name: building with -Werror"
jobs=()
build check-asan clang "${san[@]}" &
jobs+=($!)
if [ "$second" = 1 ]; then
    build check-second gcc-14 "${san[@]}" &
    jobs+=($!)
fi
build check-plain clang &
jobs+=($!)
if [ "$thread" = 1 ]; then
    build check-thread clang -fsanitize=thread &
    jobs+=($!)
fi
for job in "${jobs[@]}"; do
    wait "$job"
done

echo "$name: clang, no sanitizer"
"$out/check-plain"
if [ "$thread" = 1 ]; then
    echo "$name: clang, thread sanitizer"
    "$out/check-thread"
fi
if [ "$second" = 1 ]; then
    echo "$name: gcc-14, ASan+UBSan"
    "$out/check-second"
fi
echo "$name: clang, ASan+UBSan"
summary=$("$out/check-asan") || {
    printf '%s\n' "$summary"
    exit 1
}

if [ "$(uname -s)" = Darwin ]; then
    echo "$name: the same checks against the real CoreFoundation"
    clang "${warn[@]}" "${common[@]}" -DREAL_COREFOUNDATION "$here/check.c" \
        -framework CoreFoundation -o "$out/check-real"
    "$out/check-real"
else
    echo "$name: PARTIAL SKIP real CoreFoundation: the host is not macOS"
fi

if clang "${warn[@]}" "${common[@]}" -fsanitize=fuzzer,address,undefined \
    -fno-sanitize-recover=all "$here/fuzz.c" "${runtime[@]}" "${link[@]}" \
    -o "$out/fuzz-libfuzzer" >/dev/null 2>&1; then
    echo "$name: running libFuzzer for 3 seconds"
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=128 -artifact_prefix="$out/" \
        >"$out/fuzz.log" 2>&1 || {
        tail -n 40 "$out/fuzz.log"
        exit 1
    }
else
    echo "$name: libFuzzer unavailable; running the standalone loop"
    clang "${warn[@]}" "${san[@]}" "${common[@]}" -DFUZZ_STANDALONE "$here/fuzz.c" \
        "${runtime[@]}" "${link[@]}" -o "$out/fuzz"
    "$out/fuzz"
fi

printf '%s\n' "$summary"
