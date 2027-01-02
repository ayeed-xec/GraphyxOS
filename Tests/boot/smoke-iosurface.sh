#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# IOSurface.framework and IOSurface.kext (Tests/images/iosurface, ADR-660): surfaces
# of one process, and one surface that two processes have. The times it prints are
# not judged: QEMU's are no machine's.
#
#   smoke-iosurface.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (2 without it) is the number of processors. The kernel collection,
# iosurface.img and trustcache.img are beside each other, as Tools/ci/gates.sh
# builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-iosurface.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-iosurface: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/iosurface-$arch machine=(--smp "${BOOT_CPUS:-2}")
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=1200
		args="debug=0x4e -v keepsyms=1 serial=3"
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=1500
		args="debug=0x14e -v keepsyms=1 -noprogress ml-timeout-global-scale=20 serial=3"
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/iosurface.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/iosurface.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'iosurface: done' >"$BUILD/iosurface-$arch.txt" 2>&1 || {
		tail -n 20 "$BUILD/iosurface-$arch.txt" >&2
		fail "$arch: it did not come to its end ($out/serial.log)"
	}
	log=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^iosurface: |: failed: ' "$log" || true
	grep -aqE '^iosurface: [0-9]+ checks, 0 failed$' "$log" ||
		fail "$arch: checks failed ($log)"
	echo "smoke-iosurface: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-iosurface: surfaces kept and shared ($*)"
