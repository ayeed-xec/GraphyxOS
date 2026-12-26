#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WP1.1: an arm64 Mach-O kernel, placed by mkkernel and entered through an
# ARM_THREAD_STATE64 LC_UNIXTHREAD, boots end to end under the arm64 loader.
# It asserts what smoke-arm64.sh asserts for the ELF kernel (the TESTKERNEL fields
# line, the hand-off and the deliberate panic), and that the loader took the
# Mach-O path.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
# Each run builds into its own directory under the generated build/ tree
# (AGENTS.md); Boot's scripts follow BOOT_BUILD_DIR. build.sh builds into a
# fresh directory inside it each run, so smokes can share one BOOT_BUILD_DIR.
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-macho-a64.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

command -v qemu-system-aarch64 >/dev/null 2>&1 || {
	echo "smoke-macho-arm64: qemu-system-aarch64 not installed" >&2
	exit 1
}
command -v ld64.lld >/dev/null 2>&1 || {
	echo "smoke-macho-arm64: ld64.lld not installed" >&2
	exit 1
}
command -v llvm-objdump >/dev/null 2>&1 || {
	echo "smoke-macho-arm64: llvm-objdump not installed" >&2
	exit 1
}
AAVMF_DIR=${AAVMF_DIR:-/usr/share/qemu-efi-aarch64}
AAVMF_CODE=${AAVMF_CODE:-$AAVMF_DIR/QEMU_EFI.fd}
if [[ ! -f "$AAVMF_CODE" ]]; then
	echo "smoke-macho-arm64: $AAVMF_CODE missing (qemu-efi-aarch64)" >&2
	exit 1
fi

paths=$(bash "$BOOT/build.sh")
# The first build= line names the run directory (read in bash, no sed: 2.2).
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"
KERNEL=$KDIR/testkernel-macho-a64
[[ -f "$KERNEL" ]] || {
	echo "smoke-macho-arm64: build.sh made no $KERNEL" >&2
	exit 1
}

# The entry is what mkkernel wrote, so read it back: an ARM_THREAD_STATE64
# thread state (flavor 6, 68 words) whose pc lies in the high half.
headers=$(llvm-objdump --macho --private-headers "$KERNEL")
if ! grep -q 'flavor ARM_THREAD_STATE64' <<<"$headers"; then
	echo "smoke-macho-arm64: $KERNEL has no ARM_THREAD_STATE64 LC_UNIXTHREAD" >&2
	exit 1
fi
if ! grep -q 'count ARM_THREAD_STATE64_COUNT' <<<"$headers"; then
	echo "smoke-macho-arm64: $KERNEL's thread state is not 68 words" >&2
	exit 1
fi
pc=$(grep -o ' pc 0x[0-9a-f]*' <<<"$headers" | head -n 1)
pc=${pc# pc 0x}
if [[ -z "$pc" ]] || (( 16#$pc < 0xfffffe0000000000 )); then
	echo "smoke-macho-arm64: the entry is not in the high half (pc ${pc:-missing})" >&2
	exit 1
fi

bash "$BOOT/image.sh" \
	--loader "$KDIR/BOOTAA64.EFI" \
	--boot-name BOOTAA64.EFI \
	--test-kernel "$KERNEL" \
	--output "$BUILD/esp-macho-a64.img"

# run-arm64.sh ends in expect-probe.sh, which requires the TESTKERNEL fields line,
# the TESTKERNEL handoff-ok line and the deliberate probe-reached panic.
bash "$BOOT/run-arm64.sh" \
	--image "$BUILD/esp-macho-a64.img" \
	--log "$BUILD/serial-macho-a64.log"

if ! grep -aq 'LOADER parsed kind=0x00000002' "$BUILD/serial-macho-a64.log"; then
	echo "smoke-macho-arm64: the loader did not parse the kernel as Mach-O" >&2
	exit 1
fi

echo "smoke-macho-arm64: arm64 Mach-O LC_UNIXTHREAD kernel booted (pc 0x$pc)"
