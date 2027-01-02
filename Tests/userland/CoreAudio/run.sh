#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds CoreAudio.framework for x86_64 and arm64 and, for each, checks that it
#
#   1. has its install name, and links CoreFoundation and libSystem and nothing else;
#   2. exports exactly what Manifests/CoreAudio/exports.txt lists;
#   3. links completely: a library in the sysroot exports every symbol that it does not have.
#
# How it behaves, Tests/host/coreaudio_framework and coreaudio_threads check. forge test sets FORGE to the
# forge that runs this script. Each run builds into a new directory and deletes nothing.

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/CoreAudio.XXXXXX")

passed=0
failed=0
check() {
	local what=$1
	shift
	if "$@" >"$out/check.log" 2>&1; then
		passed=$((passed + 1))
	else
		failed=$((failed + 1))
		echo "FAIL: $what" >&2
		head -n 20 "$out/check.log" >&2
	fi
}

linked() {
	local headers names
	headers=$(llvm-objdump --macho --dylibs-used "$1")
	echo "$headers"
	names=$(grep -c 'compatibility version' <<<"$headers")
	[ "$names" -eq 3 ] &&
		grep -q '/System/Library/Frameworks/CoreAudio.framework/Versions/A/CoreAudio ' <<<"$headers" &&
		grep -q '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation ' <<<"$headers" &&
		grep -q '/usr/lib/libSystem.B.dylib ' <<<"$headers"
}

complete() {
	local sysroot=$2/sysroot file missing
	missing=$(comm -23 <(llvm-nm -uj "$1" | LC_ALL=C sort -u) <(
		for file in "$sysroot"/*/usr/lib/*.dylib "$sysroot"/*/usr/lib/system/*.dylib \
			"$sysroot"/CoreFoundation/System/Library/Frameworks/*.framework/Versions/A/CoreFoundation; do
			[ ! -f "$file" ] || llvm-nm -gUj "$file"
		done | LC_ALL=C sort -u
	))
	echo "$missing"
	[ -z "$missing" ]
}

exported() {
	diff -u <(grep '^_' "$root/Manifests/CoreAudio/exports.txt" | sort -u) <(llvm-nm -gUj "$1" | sort -u)
}

for arch in x86_64 arm64; do
	if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" CoreAudio >"$out/$arch.log" 2>&1; then
		tail -n 20 "$out/$arch.log" >&2
		echo "CoreAudio: forge build -t $arch-graphyx failed" >&2
		failed=$((failed + 3))
		continue
	fi
	library=$out/$arch-graphyx/CoreAudio/CoreAudio.framework/Versions/A/CoreAudio
	check "$arch: what it links" linked "$library"
	check "$arch: exports" exported "$library"
	check "$arch: every symbol is there" complete "$library" "$out/$arch-graphyx"
done

echo "CoreAudio: $passed passed, $failed failed"
