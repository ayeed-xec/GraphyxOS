#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# IOKit.framework (Tests/images/iokit, ADR-1275): the registry of the machine, and every
# kind of call, queue and notification against a driver with known answers
# (Tests/kexts/iokit), which only this test's kernel collection carries.
#
#   smoke-iokit.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (2 without it) is the number of processors. iokit.kc, iokit.img and
# trustcache.img are beside each other, as Tools/ci/gates.sh builds them;
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name a collection in the same directory.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-iokit.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-iokit: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/iokit-$arch machine=(--smp "${BOOT_CPUS:-2}")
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
	collection=$from/iokit.kc # with the test driver
	for file in "$collection" "$from/iokit.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/iokit.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'iokit: done' >"$BUILD/iokit-$arch.txt" 2>&1 || {
		tail -n 20 "$BUILD/iokit-$arch.txt" >&2
		fail "$arch: it did not come to its end ($out/serial.log)"
	}
	log=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^iokit: |: failed: |^    (it is|the forms)' "$log" || true
	grep -aqE '^iokit: [0-9]+ checks, 0 failed$' "$log" ||
		fail "$arch: checks failed ($log)"
	echo "smoke-iokit: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-iokit: found, read, called and told ($*)"
