#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Times our CoreGraphics on the scenes of Tests/probes/coregraphics/speed, built as the framework
# is. On a Mac the probe gives macOS's own numbers for the same scenes (ADR-902). The suite fails
# only when a scene does not draw; speeds are printed and not judged here.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

framework="$root/Frameworks/CoreGraphics"
standin="$root/Tests/host/corefoundation"
clang -std=gnu11 -O2 -ffp-contract=off -Wall -Wextra -Werror -Wno-unused-function \
    -I "$standin/include" -I "$framework/include" -I "$framework/src" \
    "$here/bench.c" "$framework"/src/*/*.c "$standin"/src/*.c -lm -lpthread -o "$out/bench"
"$out/bench" | tee "$out/bench.txt"
scenes=$(grep -c '^scene ' "$out/bench.txt")
empty=$(grep -c ' pixels-how=\(area\|covered\) checksum=0$' "$out/bench.txt" || true)
echo "coregraphics_bench: $scenes scenes, $empty drew nothing"
[ "$empty" -eq 0 ]
