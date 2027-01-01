#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for the event layouts of IOHIDFamily with our patch series (ADR-622):
# each field of each event against what macOS showed (probe R130).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
results="$root/Tests/probes/results/20261231T105334Z-Mac15,6-25D125-disk.txt"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/iohid_events.XXXXXX")"

clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
for tree in IOHIDFamily IOHIDEventHeaders; do
    cp -R "$root/Kernel/Extensions/$tree" "$out/$tree"
    patches="$root/Manifests/$tree/patches"
    while read -r entry; do
        case $entry in
            '' | '#'*) continue ;;
        esac
        (cd "$out/$tree" && "$out/patchseries" -p 1 "$patches/$entry")
    done <"$patches/series"
done
mkdir -p "$out/include/IOKit"
ln -s "$out/IOHIDEventHeaders/IOHIDFamily" "$out/include/IOKit/hid"

checks() { # <compiler>
    "$1" -std=gnu++17 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
        -Wall -Wextra -Werror -Wshadow -I "$here/include" -isystem "$out/include" \
        -isystem "$out/IOHIDFamily/IOHIDFamily" -o "$out/check-$1" "$here/check.cpp"
    "$out/check-$1" "$results"
}
checks clang++
if command -v g++-14 >/dev/null 2>&1; then
    checks g++-14
else
    echo "iohid_events: PARTIAL SKIP g++-14: not installed"
fi
echo "iohid_events: all checks passed"
