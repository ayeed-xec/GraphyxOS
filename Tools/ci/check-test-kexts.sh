#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The kexts under Tests/kexts do what no system should offer: one stops a driver when a
# program asks (ADR-634). This fails when a kernel collection that is not made for their
# test has one of them in it.
#
#   check-test-kexts.sh COLLECTION...
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
[[ $# -gt 0 ]] || {
	echo "usage: check-test-kexts.sh COLLECTION..." >&2
	exit 2
}

ids=()
for plist in "$root"/Tests/kexts/*/Info.plist; do
	id=
	while IFS= read -r line; do
		if [[ "$line" == *'<key>CFBundleIdentifier</key>'* ]]; then
			IFS= read -r line
			line=${line#*<string>}
			id=${line%%</string>*}
			break
		fi
	done <"$plist"
	[[ "$id" =~ ^[A-Za-z0-9.-]+$ ]] || {
		echo "error: E-TEST-KEXT: $plist names no bundle" >&2
		exit 1
	}
	ids+=("$id")
done

failed=0
for collection in "$@"; do
	# Every collection names the kernel's own interfaces; a file that does not is none, or
	# hides its names, and then nothing can be said about it.
	LC_ALL=C grep -aqF com.apple.kpi.libkern "$collection" || {
		echo "error: E-TEST-KEXT: $collection is no kernel collection that can be read" >&2
		failed=1
		continue
	}
	for id in "${ids[@]}"; do
		if LC_ALL=C grep -aqE "(^|[^A-Za-z0-9.-])${id//./\\.}([^A-Za-z0-9.-]|\$)" "$collection"; then
			echo "error: E-TEST-KEXT: $collection has $id, which is for a test alone" >&2
			failed=1
		fi
	done
done
[[ $failed -eq 0 ]] || exit 1
echo "test kexts OK: none of ${#ids[@]} in $# collection(s)"
