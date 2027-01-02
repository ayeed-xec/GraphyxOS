#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# powerd as launchd's job, and what asks it for things (Tests/images/power): assertions,
# power sources, settings, pmset and caffeinate, by root and by an ordinary user.
#
#   smoke-power.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (2 without it) is the number of processors. power.img and
# trustcache.img are beside the kernel collection that XNU_KERNELCACHE or
# XNU_ARM64_KERNELCACHE names, as Tools/ci/gates.sh builds them.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-power.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-power: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/power-$arch machine=(--smp "${BOOT_CPUS:-2}")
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
	for file in "$collection" "$from/power.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/power.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'power: done' >"$BUILD/power-$arch.txt" 2>&1 || {
		tail -n 20 "$BUILD/power-$arch.txt" >&2
		fail "$arch: it did not come to its end ($out/serial.log)"
	}
	log=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^power: |: failed: |^    it is' "$log" || true
	grep -aqE '^power: [0-9]+ checks, 0 failed$' "$log" ||
		fail "$arch: checks failed ($log)"
	echo "smoke-power: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-power: asked and answered ($*)"
