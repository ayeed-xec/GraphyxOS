#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Measure the Objective-C runtime on xnu: a message, the reference count, the autorelease
# pool, a weak load, CoreFoundation's objects, and the start of a program. Process 1 is
# Tests/images/objc-speed. QEMU's -icount moves the clock one nanosecond with each
# instruction, so the figures are instructions, the same on every host.
#
#   bench-objc.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. objc-speed.img
# and trustcache.img, which lists every Mach-O file in it (ADR-165), are beside them.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-bench-objc.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
export QEMU_ARGS="${QEMU_ARGS:+$QEMU_ARGS }-icount shift=0,sleep=off"

fail() {
	echo "bench-objc: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run machine=()
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		# As in smoke-userland.sh: XNU does not run on QEMU's "max".
		machine=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/objc-speed-$arch file
	from=$(dirname "$collection")
	for file in "$collection" "$from/objc-speed.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/objc-speed.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout 1800 \
		"${machine[@]}" \
		--until 'initproc failed to start' >"$out.run" 2>&1 || {
		tail -n 5 "$out.run" >&2
		fail "$arch: the boot failed"
	}
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	echo "== $arch, instructions"
	grep -aE '^speed: ' "$out/serial.txt" || true
	! grep -aqE '^speed: failed: ' "$out/serial.txt" || fail "$arch: a program failed"
	grep -aqE '^speed: end$' "$out/serial.txt" || fail "$arch: the run did not end"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
