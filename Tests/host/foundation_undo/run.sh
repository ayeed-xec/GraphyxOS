#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# Runs the cases of probe foundation/undo against Apple's NSUndoManager and against our
# NSUndoManager.m built under other class names, and compares both outputs.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Darwin ]; then
    # Every case is compared with Apple's Foundation in the same process. What runs without a
    # Mac is the same class in the booted system: Tests/images/userland/foundation-undo.m.
    echo "foundation_undo: SKIP: the comparison with Apple's Foundation needs a Mac"
    exit 77
fi
mkdir -p "$root/.scratch/foundation_undo"
out=$(mktemp -d "$root/.scratch/foundation_undo/run.XXXXXX")
echo "output in $out"
compiler=$(xcrun --find clang)
SDKROOT=$(xcrun --show-sdk-path)
export SDKROOT
common=(-arch "$(uname -m)" -O1 -w -fobjc-arc -fobjc-weak -fblocks -fobjc-exceptions -fexceptions -framework Foundation)

"$compiler" "${common[@]}" "$here/checks.m" -o "$out/apple"
"$compiler" "${common[@]}" -fno-objc-arc -D OURS -include "$here/ours.h" -I "$here" \
    -c "$root/Frameworks/Foundation/src/NSUndoManager.m" -o "$out/ours.o"
"$compiler" "${common[@]}" -D OURS -I "$here" "$here/checks.m" "$out/ours.o" -o "$out/ours"

"$out/apple" > "$out/apple.txt"
"$out/ours" > "$out/ours.txt"
if diff -u "$out/apple.txt" "$out/ours.txt" > "$out/diff.txt"; then
    echo "foundation_undo: $(wc -l < "$out/apple.txt" | tr -d ' ') cases, 0 failed"
else
    head -60 "$out/diff.txt"
    echo "foundation_undo: differences found"
    exit 1
fi
