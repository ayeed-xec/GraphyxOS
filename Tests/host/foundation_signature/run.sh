#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# Runs the NSMethodSignature cases against Apple's Foundation and against our
# NSMethodSignature.m built under another class name, and compares both outputs.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
out=$(mktemp -d "$root/.scratch/foundation_signature.XXXXXX")
echo "output in $out"
compiler=$(xcrun --find clang)
SDKROOT=$(xcrun --show-sdk-path)
export SDKROOT
common=(-arch "$(uname -m)" -O1 -w -fobjc-arc -fblocks -fobjc-exceptions -fexceptions -framework Foundation)

"$compiler" "${common[@]}" "$here/checks.m" -o "$out/apple"
"$compiler" "${common[@]}" -fno-objc-arc -D OURS -include "$here/ours.h" -I "$here" \
    -Wno-objc-designated-initializers -c "$root/Frameworks/Foundation/src/NSMethodSignature.m" -o "$out/ours.o"
"$compiler" "${common[@]}" -D OURS -I "$here" "$here/checks.m" "$out/ours.o" -o "$out/ours"

"$out/apple" > "$out/apple.txt"
"$out/ours" > "$out/ours.txt"
if diff -u "$out/apple.txt" "$out/ours.txt" > "$out/diff.txt"; then
    total=$(wc -l < "$out/apple.txt")
    echo "foundation_signature: $total cases, 0 failed"
else
    head -80 "$out/diff.txt"
    echo "foundation_signature: differences found"
    exit 1
fi
