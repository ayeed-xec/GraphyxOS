#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot xnu into Apple's own tests of the Objective-C runtime (ADR-271). Process 1 is
# Tests/images/objc-suite, which runs what Tools/objctest compiled and judges it. Its exit
# status is 42 when every test passes but those that
# Tests/conformance/objc4/known-failures.txt names, and none of these does.
#
#   smoke-objc.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. objc-suite.img
# and trustcache.img, which lists every Mach-O file in it (ADR-165), are beside them.
# The architectures boot side by side: most of a run is one test after another.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-objc.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-objc: $*" >&2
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
	local from out=$BUILD/objc-$arch file
	from=$(dirname "$collection")
	for file in "$collection" "$from/objc-suite.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/objc-suite.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout 3600 \
		"${machine[@]}" \
		--until 'initproc failed to start' >"$out.run" 2>&1 || {
		tail -n 5 "$out.run" >&2
		fail "$arch: the boot did not end"
	}
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aE '^(FAIL|objc4): ' "$out/serial.txt" || true
	grep -aqE '^objc4: [0-9]+ tests, .* 0 not as expected$' "$out/serial.txt" ||
		fail "$arch: the suite did not go as expected"
	grep -aqE 'initproc failed to start .*\(signal 0, exit status 42 \)$' "$out/serial.txt" ||
		fail "$arch: process 1 did not exit with 42"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
pids=()
for arch in "$@"; do
	boot "$arch" >"$BUILD/objc-$arch.txt" 2>&1 &
	pids+=($!)
done
status=0
for pid in "${pids[@]}"; do
	wait "$pid" || status=1
done
for arch in "$@"; do
	echo "== $arch"
	cat "$BUILD/objc-$arch.txt"
done
[[ "$status" -eq 0 ]] || fail "failed"
echo "smoke-objc: Apple's tests of the Objective-C runtime ran on xnu ($*)"
