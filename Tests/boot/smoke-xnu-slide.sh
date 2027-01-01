#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The kernel's address (Docs/design/BOOT-TRUST.md section 10, ADR-820 and
# ADR-821). The loader draws a slide for xnu at every boot and tells the
# kernel. On x86_64 it moves the kernel by it and xnu moves the kexts; on arm64
# xnu moves all of the collection. This test boots the real kernel collection
# and reads what xnu itself says about where it runs:
#   - the slide is not zero, is a whole number of steps (2 MiB on x86_64,
#     32 MiB on arm64), and the kernel that was moved by it runs T0 as
#     /sbin/launchd to its end;
#   - boots differ: the loader had many places to choose from and two boots
#     did not get the same one (a third is made if they did, so that one equal
#     draw in 255 does not fail the test);
#   - with policy bit 3, a fixed address, the slide is zero.
# A kernel that cannot be moved and has no such policy is refused in
# Tests/boot/smoke-trust.sh, and the loader's arithmetic is checked on the
# host in Tests/boot/handoff-units.sh.
#
# The images are signed with developer mode, because the kernel's console on
# the serial port is what the test reads.
#
#   smoke-xnu-slide.sh [x86_64|arm64]...      (both without an argument)
#
# Tools/ci/gates.sh builds the files; XNU_KERNELCACHE, XNU_RAMDISK and
# XNU_TRUSTCACHE name them for x86_64, XNU_ARM64_* for arm64.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-slide.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-xnu-slide: $*" >&2
	exit 1
}

# boot ARCH NAME POLICY: boots the collection to the end of T0 and sets SLIDE,
# the slide xnu reports in hex without a prefix, and KIND. x86_64 xnu says it
# at the start; arm64 xnu says it in the report it writes when T0 has ended.
boot() {
	local arch=$1 name=$2 policy=$3 out=$BUILD/$1-$2 text
	bash "$BOOT/$RUN" --kernel "$COLLECTION" --ramdisk "$RAMDISK" --trustcache "$TRUSTCACHE" \
		--policy "$policy" --out "$out" --timeout 300 --until "$UNTIL" \
		>"$out.txt" 2>&1 || {
		tail -n 30 "$out.txt" >&2
		fail "$arch: $name: the system did not run T0 to its end ($out/serial.log)"
	}
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aq 'exit status 42' "$out/serial.txt" ||
		fail "$arch: $name: T0 did not run to its end ($out/serial.log)"
	if [[ $arch == arm64 ]]; then
		text=$(grep -aoE -m1 'KernelCache slide: 0x[0-9a-f]{16}' "$out/serial.txt") ||
			fail "$arch: $name: xnu did not report its slide ($out/serial.log)"
		SLIDE=${text#KernelCache slide: 0x}
		KIND=dynamic
		((16#$SLIDE != 0)) || KIND='static and ignored'
		return
	fi
	text=$(grep -aoE -m1 'KASLR slide: 0x[0-9a-f]{16} (dynamic|static and ignored)' "$out/serial.txt") ||
		fail "$arch: $name: xnu did not report its slide ($out/serial.log)"
	KIND=${text##*0x???????????????? }
	text=${text#KASLR slide: 0x}
	SLIDE=${text%% *}
}

one() {
	local arch=$1
	case $arch in
	x86_64)
		COLLECTION=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		RAMDISK=${XNU_RAMDISK:-$ROOT/build/xnu-boot/launchd}
		TRUSTCACHE=${XNU_TRUSTCACHE:-$ROOT/build/xnu-boot/trustcache.img}
		RUN=run-xnu.sh
		UNTIL='exit status 42'
		STEP=$((0x200000))
		;;
	arm64)
		COLLECTION=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		RAMDISK=${XNU_ARM64_RAMDISK:-$ROOT/build/xnu-boot-arm64/launchd}
		TRUSTCACHE=${XNU_ARM64_TRUSTCACHE:-$ROOT/build/xnu-boot-arm64/trustcache.img}
		RUN=run-xnu-arm64.sh
		UNTIL='Kernel text exec slide:'
		STEP=$((0x2000000))
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local name
	for name in "$COLLECTION" "$RAMDISK" "$TRUSTCACHE"; do
		[[ -f "$name" ]] || fail "no $name (Tools/ci/gates.sh builds it)"
	done

	# Developer mode and the kernel debugger, as every boot test that reads
	# the kernel's console: policy 0x5.
	local seen=() choices
	for name in first second third; do
		boot "$arch" "$name" 0x5
		[[ $KIND == dynamic ]] || fail "$arch: $name: xnu took its address as fixed: $KIND"
		((16#$SLIDE != 0)) || fail "$arch: $name: the slide is zero"
		((16#$SLIDE % STEP == 0)) || fail "$arch: $name: slide 0x$SLIDE is no whole number of steps of $((STEP >> 20)) MiB"
		choices=$(grep -aoE -m1 'LOADER slide choices=0x[0-9a-f]+' "$BUILD/$arch-$name/serial.txt") ||
			fail "$arch: $name: the loader did not say how many places it had"
		((16#${choices##*=0x} >= 64)) ||
			fail "$arch: $name: the loader had too few places to choose from: $choices"
		seen+=("$SLIDE")
		echo "smoke-xnu-slide: $arch: $name boot: xnu runs at slide 0x$SLIDE and T0 ran to its end ($choices)"
		if [[ ${#seen[@]} -ge 2 && ${seen[0]} != "$SLIDE" ]]; then
			break
		fi
	done
	[[ ${#seen[@]} -ge 2 && ${seen[0]} != "${seen[-1]}" ]] ||
		fail "$arch: three boots got the same slide 0x$SLIDE"
	echo "smoke-xnu-slide: $arch: boots differ: ${seen[*]}"

	# The same with a fixed address signed into the policy: 0xd.
	boot "$arch" fixed 0xd
	[[ $KIND == 'static and ignored' && $((16#$SLIDE)) == 0 ]] ||
		fail "$arch: fixed: xnu reports slide 0x$SLIDE ($KIND) under a fixed-address policy"
	grep -aFq 'LOADER slide fixed' "$BUILD/$arch-fixed/serial.txt" ||
		fail "$arch: fixed: the loader did not say the address is fixed"
	echo "smoke-xnu-slide: $arch: policy bit 3: the kernel runs where it was linked"
}

if [[ $# -eq 0 ]]; then
	set -- x86_64 arm64
fi
for arch in "$@"; do
	one "$arch"
done
