#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What is written to a disk is there after a restart (ADR-201). xnu boots twice
# with the same NVMe disk: Tests/boot/disk, as /sbin/launchd, writes a partition
# and checks it, the second start finds it all again and restarts the machine
# itself, and then the image is read here, outside of the machine.
#
#   smoke-disk.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. The root,
# disk.img, and trustcache.img, which lists the program (ADR-165), are beside them.
# BOOT_CPUS (1 without it) is the number of processors.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-disk.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-disk: $*" >&2
	exit 1
}

# boot ARCH START UNTIL PATTERN...: the serial log has to hold each pattern, in order.
# An empty UNTIL is a machine that has to restart by itself, which ends QEMU.
boot() {
	local arch=$1 start=$2 until=$3 collection run timeout
	local machine=(--smp "${BOOT_CPUS:-1}")
	shift 3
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
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/disk-$arch-$start file end=""
	from=$(dirname "$collection")
	for file in "$collection" "$from/disk.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	[[ -n "$until" ]] || end="-action shutdown=poweroff"
	QEMU_ARGS=$end bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/disk.img" \
		--trustcache "$from/trustcache.img" \
		--disk "$BUILD/$arch.raw" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until "$until" | tee "$out.run"
	[[ -n "$until" ]] || grep -qF '(qemu status 0)' "$out.run" ||
		fail "$arch, $start start: the machine did not restart"
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aE '^disk: (.*FAILED|.*/s$)' "$out/serial.txt" || true
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			fail "$arch, $start start: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	echo "smoke-disk: $arch, $start start: $(grep -acE '^disk: .*: ok$' "$out/serial.txt") checks passed"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
clang -std=gnu17 -O2 -Wall -Wextra -Werror -o "$BUILD/image" "$ROOT/Tests/boot/disk/image.c"
for arch in "$@"; do
	"$BUILD/image" create "$BUILD/$arch.raw"
	# On x86_64 the platform publishes no device before the boot processor
	# takes interrupts (ACPIPlatformExpert::configure). Only one processor is
	# asked for the two lines: several can print at once and mix them.
	order=()
	[[ $arch != x86_64 || ${BOOT_CPUS:-1} -ne 1 ]] || order=('^ACPICPU: cpu 0 apic [0-9]+ up$' '^ECAMHostBridge: ')
	boot "$arch" first 'initproc failed to start' \
		"${order[@]}" \
		'^IONVMeController: .* KiB a transfer$' \
		'^disk: begin$' \
		'^disk: the first start$' \
		'^disk: all checks passed$' \
		'initproc failed to start .*\(signal 0, exit status 42 \)$'
	"$BUILD/image" check "$BUILD/$arch.raw"
	boot "$arch" second '' \
		'^disk: begin$' \
		'^disk: a later start, the disk has its mark$' \
		'^disk: all checks passed$' \
		'^MACH Reboot$'
	! grep -a 'did not confirm its shutdown' "$BUILD/disk-$arch-second/serial.txt" >&2 ||
		fail "$arch: the controller was not shut down"
	"$BUILD/image" check "$BUILD/$arch.raw"
done
echo "smoke-disk: a disk kept its data over a restart ($*)"
