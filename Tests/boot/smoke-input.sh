#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# IOHIDFamily and IOHIDSystem in a running system (ADR-622, ADR-624). A program makes
# a keyboard and a mouse, types 10,000 keys and reads every event in order; without
# entitlements it is refused; broken descriptors do not stop the kernel
# (Tests/images/input/input.c).
#
#   smoke-input.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# input.img and trustcache.img are beside each other, as Tools/ci/gates.sh builds
# them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-input.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-input: $*" >&2
	exit 1
}

# boot ARCH: every check of the program passes, in it and in the one without rights.
boot() {
	local arch=$1 collection run timeout machine=(--smp "${BOOT_CPUS:-1}")
	local want from out=$BUILD/input-$arch file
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
	for file in "$collection" "$from/input.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/input.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'input: done'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	if grep -aE '^(input|clients)\.c:[0-9]+: failed' "$out/serial.txt" >&2; then
		fail "$arch: a check failed ($out/serial.log)"
	fi
	for want in '^denied: [1-9][0-9]* checks, 0 failed$' \
		'^console user: [1-9][0-9]* checks, 0 failed$' \
		'^refused listener: [1-9][0-9]* checks, 0 failed$' \
		'^early opener: [1-9][0-9]* checks, 0 failed$' \
		'^clients: [1-9][0-9]* checks, 0 failed$' \
		'^input: 20000 key events in order$' \
		'^input: a pen that leaves lets go$' \
		'^input: [1-9][0-9]* checks, 0 failed$'; do
		grep -aqE "$want" "$out/serial.txt" || fail "$arch: the serial log lacks: $want"
	done
	echo "smoke-input: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-input: every key arrives in order ($*)"
