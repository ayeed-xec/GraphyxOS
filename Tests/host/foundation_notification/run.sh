#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# Runs the NSNotification cases of probe foundation/notifications against Apple's Foundation and
# against our NSNotification.m built under other class names, and compares both outputs.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Darwin ]; then
    # Every case is compared with Apple's Foundation in the same process. What runs without a
    # Mac is the same classes in the booted system: Tests/images/userland/foundation-*.m.
    echo "foundation_notification: SKIP: the comparison with Apple's Foundation needs a Mac"
    exit 77
fi
mkdir -p "$root/.scratch/foundation_notification"
out=$(mktemp -d "$root/.scratch/foundation_notification/run.XXXXXX")
echo "output in $out"
compiler=$(xcrun --find clang)
SDKROOT=$(xcrun --show-sdk-path)
export SDKROOT
common=(-arch "$(uname -m)" -O1 -w -fobjc-arc -fblocks -fobjc-exceptions -fexceptions -framework Foundation)

"$compiler" "${common[@]}" "$here/checks.m" -o "$out/apple"
"$compiler" "${common[@]}" -fno-objc-arc -D OURS -include "$here/ours.h" -I "$here" \
    -Wno-objc-designated-initializers -c "$root/Frameworks/Foundation/src/NSNotification.m" -o "$out/ours.o"
"$compiler" "${common[@]}" -D OURS -I "$here" "$here/checks.m" "$out/ours.o" -o "$out/ours"

"$compiler" "${common[@]}" "$here/center.m" -o "$out/center_apple"
"$compiler" "${common[@]}" -fno-objc-arc -Wno-objc-designated-initializers -fobjc-weak -D OURS -include "$here/ours.h" \
    -I "$here" -I "$root/Frameworks/Foundation/src" -c "$root/Frameworks/Foundation/src/NSNotificationCenter.m" -o "$out/center_ours.o"
"$compiler" "${common[@]}" -fno-objc-arc -Wno-objc-designated-initializers -D OURS -include "$here/ours.h" \
    -I "$here" -c "$root/Frameworks/Foundation/src/NSNotificationQueue.m" -o "$out/queue_ours.o"
"$compiler" -arch "$(uname -m)" -O1 -w -I "$root/Frameworks/Foundation/src" \
    -c "$root/Frameworks/Foundation/src/NotificationTable.c" -o "$out/table_ours.o"
"$compiler" "${common[@]}" -fobjc-weak -D OURS -I "$here" "$here/center.m" "$out/ours.o" \
    "$out/center_ours.o" "$out/queue_ours.o" "$out/table_ours.o" -o "$out/center_ours"

"$out/apple" > "$out/apple.txt"
"$out/ours" > "$out/ours.txt"
"$out/center_apple" > "$out/center_apple.txt"
"$out/center_ours" > "$out/center_ours.txt"
if diff -u "$out/apple.txt" "$out/ours.txt" > "$out/diff.txt" &&
   diff -u "$out/center_apple.txt" "$out/center_ours.txt" > "$out/center_diff.txt"; then
    total=$(( $(wc -l < "$out/apple.txt") + $(wc -l < "$out/center_apple.txt") ))
    echo "foundation_notification: $total cases, 0 failed"
else
    head -40 "$out/diff.txt" "$out/center_diff.txt" 2>/dev/null
    echo "foundation_notification: differences found"
    exit 1
fi
