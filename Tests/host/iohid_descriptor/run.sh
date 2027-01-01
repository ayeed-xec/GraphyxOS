#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for the report descriptor parser of IOHIDFamily with our patch
# series (ADR-623): clang and gcc-14, address and undefined sanitizers, every
# allocation failing in turn, and a fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/iohid_descriptor.XXXXXX")"

clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
cp -R "$root/Kernel/Extensions/IOHIDFamily" "$out/src"
patches="$root/Manifests/IOHIDFamily/patches"
while read -r entry; do
    case $entry in
        '' | '#'*) continue ;;
    esac
    (cd "$out/src" && "$out/patchseries" -p 1 "$patches/$entry")
done <"$patches/series"

parser="$out/src/IOHIDSystem/IOHIDDescriptorParser"
inc=(-I "$here" -isystem "$here/include" -isystem "$out/src/IOHIDSystem/IOKit/hidsystem"
     -isystem "$out/src/IOHIDFamily")
# shellcheck disable=SC2054 # the commas belong to the flag
san=(-std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all)
warn=(-Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes -Wmissing-prototypes)

# build <compiler> <output> <main source> [flag...]
build() {
    local cc=$1 output=$2 main=$3 objects=() source object
    shift 3
    mkdir -p "$output.d"
    # The parser is Apple's; its warnings are not ours.
    for source in "$parser"/*.c; do
        object="$output.d/$(basename "$source" .c).o"
        "$cc" "${san[@]}" "$@" -w -include "$here/include/IOKit/IOTypes.h" -Dcalloc=parser_calloc \
            "${inc[@]}" -c -o "$object" "$source"
        objects+=("$object")
    done
    "$cc" "${san[@]}" "$@" "${warn[@]}" "${inc[@]}" -o "$output" "$main" "$here/walk.c" "${objects[@]}"
}

checks() { # <compiler>
    build "$1" "$out/check-$1" "$here/check.c"
    "$out/check-$1"
}
fuzz() {
    build clang "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    (cd "$out" && ./fuzz -max_total_time="${FUZZ_SECONDS:-5}" -max_len=512 -timeout=5)
}

# The parts share nothing but the patched source, so they run side by side.
parts=()
part() { # <name> <command...>
    local name=$1
    shift
    (set -e; "$@") >"$out/$name.log" 2>&1 &
    parts+=("$name:$!")
}
part clang checks clang
if command -v gcc-14 >/dev/null 2>&1; then
    part gcc-14 checks gcc-14
else
    echo "iohid_descriptor: PARTIAL SKIP gcc-14: not installed"
fi
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    part fuzz fuzz
else
    echo "iohid_descriptor: PARTIAL SKIP fuzzer: this clang has none"
fi
bad=0
for entry in "${parts[@]}"; do
    status=0
    wait "${entry##*:}" || status=$?
    tail -n 25 "$out/${entry%%:*}.log"
    if [ "$status" -ne 0 ]; then
        echo "iohid_descriptor: ${entry%%:*} failed with status $status" >&2
        bad=1
    fi
done
[ "$bad" = 0 ] || exit 1
echo "iohid_descriptor: all checks passed"
