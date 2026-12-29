#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The 82574L driver (IO82574L.kext) on QEMU's e1000e: on both architectures
# en0 must appear with the card's MAC address and a 1000 Mbps full-duplex link
# (ADR-380). The kernel cache, disk.img and trustcache.img, built by
# Tools/ci/gates.sh, are beside each other; XNU_KERNELCACHE and
# XNU_ARM64_KERNELCACHE name the kernel collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-network.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-network: $*" >&2
	exit 1
}

# boot ARCH: the serial log must show en0 with the MAC and link before initproc.
boot() {
	local arch=$1 collection run timeout machine=()
	local from out=$BUILD/network-$arch file
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=300
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=600
		machine=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/disk.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/disk.img" \
		--trustcache "$from/trustcache.img" \
		--nic \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'initproc failed to start'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	if grep -aE '^IO82574LController: (cannot|the 82574L is gone)' "$out/serial.txt" >&2; then
		fail "$arch: the 82574L driver reported a failure"
	fi
	local line
	line=$(grep -anE '^IO82574LController: en0 mac 52:54:00:12:34:56 link up 1000 Mbps full duplex$' \
		"$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
	if [[ -z "$line" ]]; then
		fail "$arch: the serial log lacks en0 with the 82574L MAC and 1000 Mbps full-duplex link"
	fi
	grep -anE 'initproc failed to start' "$out/serial.txt" >/dev/null ||
		fail "$arch: initproc did not run"
	echo "smoke-network: $arch: en0 52:54:00:12:34:56 link up 1000 Mbps full duplex"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-network: en0 comes up on the 82574L ($*)"
