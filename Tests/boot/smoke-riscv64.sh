#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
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
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-riscv64.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

command -v qemu-system-riscv64 >/dev/null || {
	echo "smoke: qemu-system-riscv64 not installed (apt-get install qemu-system-misc qemu-efi-riscv64 opensbi)" >&2
	exit 1
}
command -v clang >/dev/null || {
	echo "smoke: clang not installed" >&2
	exit 1
}

paths=$(bash "$BOOT/build.sh")
printf '%s\n' "$paths"
# The first build= line names the run directory (read in bash, no sed: 2.2).
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"
bash "$BOOT/image.sh" \
	--loader "$KDIR/BOOTRISCV64.EFI" \
	--test-kernel "$KDIR/testkernel-riscv64.elf" \
	--boot-name BOOTRISCV64.EFI \
	--startup '\EFI\BOOT\BOOTRISCV64.EFI' \
	--output "$BUILD/esp-r64.img"
bash "$BOOT/run-riscv64.sh" \
	--image "$BUILD/esp-r64.img" \
	--log "$BUILD/serial-r64.log"
bash "$BOOT/symbolicate.sh" \
	--log "$BUILD/serial-r64.log" \
	--elf "$KDIR/testkernel-riscv64.elf" \
	--out "$BUILD/symbolicated-r64.txt" \
	--expect-frames "kmain probe_layer1 probe_layer2 probe_layer3"

echo "==== smoke: symbolicated panic backtrace ===="
cat "$BUILD/symbolicated-r64.txt"
echo "==== smoke: end ===="
