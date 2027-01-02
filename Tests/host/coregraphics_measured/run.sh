#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The probes of Tests/probes/coregraphics built with our CoreGraphics on this host,
# and every line they print compared with the line macOS printed (compare.c).
# What is not the same is named in differences.txt.
#
# The Mac printed the lines once as arm64 and once as x86_64, and each processor has its own.
# PROCESSOR=arm64 on an x86_64 host builds static programs for arm64 and runs them under qemu-user.
#
# The lines of clip, dashes, gradient and hairline come from macOS 26.6.2, those of all others from
# 26.3.
#
# Three probes are left out: library asks
# the macOS image itself; types needs the window side, and coregraphics_headers has
# the sizes, offsets and values it printed; speed is coregraphics_bench.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
framework="$root/Frameworks/CoreGraphics"
standin="$root/Tests/host/corefoundation"
results="${RESULTS:-$root/Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt}"
newer="$root/Tests/probes/results/20270102T054741Z-Mac16,12-25G83-disk.txt"
probes=(bitmap blend clip color dashes data fill geometry gradient gstate hairline image path stroke)
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/coregraphics_measured.XXXXXX")"
echo "coregraphics_measured: output in $out"

case $(uname -m) in
aarch64 | arm64) host=arm64 ;;
*) host=$(uname -m) ;;
esac
processor=${PROCESSOR:-$host}
target=()
runner=()
if [ "$processor" != "$host" ]; then
    if [ "$processor" != arm64 ]; then
        echo "coregraphics_measured: cannot run $processor programs on $host" >&2
        exit 1
    fi
    target=(--target=aarch64-linux-gnu -static)
    runner=("$(command -v qemu-aarch64-static || command -v qemu-aarch64)")
fi
flags=(-std=gnu11 -O2 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter -Werror
       -I "$standin/include"
       -I "$framework/include" -I "$framework/src")
mkdir -p "$out/objects"
jobs=()
for source in "$framework"/src/*/*.c "$standin"/src/*.c "$here/later.c"; do
    clang "${target[@]}" "${flags[@]}" -c "$source" \
        -o "$out/objects/$(basename "$(dirname "$source")")-$(basename "$source" .c).o" &
    jobs+=("$!")
done
clang "${flags[@]}" "$here/compare.c" -lm -o "$out/compare" &
jobs+=("$!")
for job in "${jobs[@]}"; do
    wait "$job"
done

# probe <name>: a probe ends programs on purpose, so what it writes to stderr is kept apart.
probe() {
    mkdir -p "$out/work-$1"
    clang "${target[@]}" "${flags[@]}" -include "$here/before.h" "$root/Tests/probes/coregraphics/$1/main.c" \
        "$out"/objects/*.o -lm -lpthread -o "$out/$1"
    "${runner[@]}" "$out/$1" "$out/work-$1" >"$out/$1.lines" 2>"$out/$1.errors"
}
jobs=()
for name in "${probes[@]}"; do
    probe "$name" &
    jobs+=("$!")
done
for job in "${jobs[@]}"; do
    wait "$job"
done

failed=0
for name in "${probes[@]}"; do
    lines=$results
    case $name in
    clip | dashes | gradient | hairline) lines=$newer ;;
    esac
    "$out/compare" "$name" "$lines" "$out/$name.lines" "$here/differences.txt" \
        "$processor" || failed=1
done
[ "$failed" -eq 0 ] || exit 1
echo "coregraphics_measured: ${#probes[@]} probes as on the Mac but for the differences listed"
