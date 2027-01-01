#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Print the executable of a kext bundle, for the checks that read its code.
#
#   Tools/ci/kext-binary.sh <bundle.kext>
#
# A bundle of personalities alone (ADR-624) has Contents/Info.plist without
# CFBundleExecutable and no Contents/MacOS: nothing is printed and the status
# is 0. Every other bundle must have Contents/MacOS/<name>; one that does not,
# such as a bundle with its plist and binary at the top, is an error, so that
# no code reaches a collection unchecked.
set -euo pipefail
[ $# -eq 1 ] || { echo "usage: kext-binary.sh <bundle.kext>" >&2; exit 2; }
kext=$1
plist=$kext/Contents/Info.plist
[ -f "$plist" ] || { echo "kext-binary: no $plist" >&2; exit 1; }
if [ ! -e "$kext/Contents/MacOS" ] && ! grep -q CFBundleExecutable "$plist"; then
    exit 0
fi
binary=$kext/Contents/MacOS/$(basename "$kext" .kext)
[ -f "$binary" ] || { echo "kext-binary: no file $binary" >&2; exit 1; }
printf '%s\n' "$binary"
