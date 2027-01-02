#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What the kernel holds a signed program to while it runs (ADR-790 to ADR-798,
# Docs/design/CODESIGN-ENFORCEMENT.md): the pages its signature has hashes of,
# the libraries it may load, the dyld variables it may be given, its
# entitlements while it is valid, and who may debug it. Process 1 of the image
# starts one program under several signatures and checks how each run ends
# (Tests/images/codesign/codesign.c).
#
#   smoke-codesign.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# codesign.img and trustcache.img are beside each other, as Tools/ci/gates.sh
# builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-codesign.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-codesign: $*" >&2
	exit 1
}

# boot ARCH: every check of the program passes.
boot() {
	local arch=$1 collection run timeout machine=(--smp "${BOOT_CPUS:-1}")
	local want from out=$BUILD/codesign-$arch file
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=400
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=600
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/codesign.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/codesign.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'codesign: done'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	if grep -aE '^codesign\.c:[0-9]+: failed' "$out/serial.txt" >&2; then
		fail "$arch: a check failed ($out/serial.log)"
	fi
	want='^codesign: [1-9][0-9]* checks, 0 failed$'
	grep -aqE "$want" "$out/serial.txt" || fail "$arch: the serial log lacks: $want"
	echo "smoke-codesign: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-codesign: signed programs run as they were signed ($*)"
