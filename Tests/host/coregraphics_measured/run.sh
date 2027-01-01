#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The probes of Tests/probes/coregraphics built with our CoreGraphics on this host,
# and every line they print compared with the line macOS printed (compare.c).
# What is not the same is named in differences.txt.
#
# Four probes are left out. clip has no lines from a Mac yet (R309); library asks
# the macOS image itself; types needs the window side, and coregraphics_headers has
# the sizes, offsets and values it printed; speed is coregraphics_bench.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
framework="$root/Frameworks/CoreGraphics"
standin="$root/Tests/host/corefoundation"
results="${RESULTS:-$root/Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt}"
probes=(bitmap blend color data fill geometry gstate image path stroke)
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/coregraphics_measured.XXXXXX")"
echo "coregraphics_measured: output in $out"

if [ "$(uname -m)" != x86_64 ]; then
    echo "coregraphics_measured: the lines are those of an x86_64 program" >&2
    exit 1
fi
flags=(-std=gnu11 -O2 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter -Werror -I "$standin/include"
       -I "$framework/include" -I "$framework/src")
mkdir -p "$out/objects"
jobs=()
for source in "$framework"/src/*/*.c "$standin"/src/*.c "$here/later.c"; do
    clang "${flags[@]}" -c "$source" \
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
    clang "${flags[@]}" -include "$here/before.h" "$root/Tests/probes/coregraphics/$1/main.c" \
        "$out"/objects/*.o -lm -lpthread -o "$out/$1"
    "$out/$1" "$out/work-$1" >"$out/$1.lines" 2>"$out/$1.errors"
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
    "$out/compare" "$name" "$results" "$out/$name.lines" "$here/differences.txt" || failed=1
done
[ "$failed" -eq 0 ] || exit 1
echo "coregraphics_measured: ${#probes[@]} probes as on the Mac but for the differences listed"
