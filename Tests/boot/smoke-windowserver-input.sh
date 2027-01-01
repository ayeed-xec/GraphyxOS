#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What is typed reaches a program's window (ADR-663, ADR-664): keyboards, a mouse and
# a tablet of IOHIDResource, the kernel's HID drivers, the window server as launchd's job, and a
# program with the key window (Tests/images/windowserver-input/main.c).
#
#   smoke-windowserver-input.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# windowserver-input.img and trustcache.img are beside each other, as
# Tools/ci/gates.sh builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the
# collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-windowserver-input.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-windowserver-input: $*" >&2
	exit 1
}

# boot ARCH: every check of the program passes.
boot() {
	local arch=$1 collection run timeout machine=(--smp "${BOOT_CPUS:-1}")
	local want from out=$BUILD/windowserver-input-$arch file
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
	for file in "$collection" "$from/windowserver-input.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	QEMU_ARGS="-device virtio-gpu-pci" bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/windowserver-input.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'typist: done'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	if grep -aE '^main\.c:[0-9]+: failed' "$out/serial.txt" >&2; then
		fail "$arch: a check failed ($out/serial.log)"
	fi
	for want in '^typist: 20000 key events, 0 wrong' '^typist: [1-9][0-9]* checks, 0 failed$'; do
		grep -aqE "$want" "$out/serial.txt" || fail "$arch: the serial log lacks: $want"
	done
	echo "smoke-windowserver-input: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-windowserver-input: what is typed arrives ($*)"
