#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/kext-binary.sh must name the executable of a kext with code, say
# nothing for a bundle of personalities alone, and fail for every bundle whose
# code the gates could not find: one without a plist, one with plist and binary
# at the top, and one that names an executable it does not have.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/kext-binary-test.XXXXXX")
with='<plist><dict><key>CFBundleExecutable</key><string>Code</string></dict></plist>'
without='<plist><dict><key>IOKitPersonalities</key><dict/></dict></plist>'

mkdir -p "$work/Code.kext/Contents/MacOS" "$work/Codeless.kext/Contents" \
	"$work/Flat.kext" "$work/NoPlist.kext/Contents/MacOS" \
	"$work/Named.kext/Contents" "$work/Unnamed.kext/Contents/MacOS" \
	"$work/Empty.kext/Contents/MacOS"
printf '%s\n' "$with" >"$work/Code.kext/Contents/Info.plist"
printf 'code\n' >"$work/Code.kext/Contents/MacOS/Code"
printf '%s\n' "$without" >"$work/Codeless.kext/Contents/Info.plist"
printf '%s\n' "$with" >"$work/Flat.kext/Info.plist"
printf 'code\n' >"$work/Flat.kext/Flat"
printf 'code\n' >"$work/NoPlist.kext/Contents/MacOS/NoPlist"
printf '%s\n' "$with" >"$work/Named.kext/Contents/Info.plist"
printf '%s\n' "$without" >"$work/Unnamed.kext/Contents/Info.plist"
printf 'code\n' >"$work/Unnamed.kext/Contents/MacOS/Unnamed"
printf '%s\n' "$without" >"$work/Empty.kext/Contents/Info.plist"

pass=0 fail=0
expect() { # <status> <output> <bundle>
	local out status
	out=$(Tools/ci/kext-binary.sh "$work/$3.kext" 2>/dev/null) && status=0 || status=$?
	if [ "$status" -eq "$1" ] && [ "$out" = "$2" ]; then pass=$((pass + 1)); else
		fail=$((fail + 1))
		echo "FAIL: $3: status $status, output '$out'" >&2
	fi
}
expect 0 "$work/Code.kext/Contents/MacOS/Code" Code
expect 0 "" Codeless
expect 1 "" Flat
expect 1 "" NoPlist
expect 1 "" Named
expect 0 "$work/Unnamed.kext/Contents/MacOS/Unnamed" Unnamed
expect 1 "" Empty
echo "kext-binary tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
