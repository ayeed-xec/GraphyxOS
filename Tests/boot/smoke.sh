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
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

command -v qemu-system-x86_64 >/dev/null 2>&1 || {
	echo "smoke: qemu-system-x86_64 not installed" >&2
	exit 1
}
command -v clang >/dev/null 2>&1 || {
	echo "smoke: clang not installed" >&2
	exit 1
}
if [[ ! -d /usr/share/OVMF ]]; then
	echo "smoke: /usr/share/OVMF missing (ovmf package not installed yet)" >&2
	exit 1
fi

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

# W1: a real command line. OVMF passes no LoadOptions, so the arguments come
# from \boot.cfg on the ESP, and the kernel prints back what it received.
CONFIG="$BUILD/boot.cfg"
printf 'boot-args=bootline w1-harness debug=0x800\n' >"$CONFIG"

bash "$BOOT/image.sh" \
	--loader "$KDIR/BOOTX64.EFI" \
	--test-kernel "$KDIR/testkernel.elf" \
	--config "$CONFIG" \
	--output "$BUILD/esp.img"

bash "$BOOT/run.sh" \
	--image "$BUILD/esp.img" \
	--log "$BUILD/serial.log"

bash "$BOOT/symbolicate.sh" \
	--log "$BUILD/serial.log" \
	--elf "$KDIR/testkernel.elf" \
	--out "$BUILD/symbolicated.txt" \
	--expect-frames "kmain probe_layer1 probe_layer2 probe_layer3"

# S04: boot_args.Video is the firmware's GOP mode, and the headless boot above
# has no graphics device at all (-vga none), so it can only prove the empty
# case. Boot the same image once more with a VGA device and require the loader
# to name the mode it handed over and the kernel to accept it.
QEMU_VGA=std bash "$BOOT/run.sh" \
	--image "$BUILD/esp.img" \
	--log "$BUILD/serial-gop.log"
grep -a 'LOADER video width=' "$BUILD/serial-gop.log"
grep -a 'TESTKERNEL handoff-ok' "$BUILD/serial-gop.log"
grep -a 'LOADER video none' "$BUILD/serial.log"
# The kernel prints the line it received on its own line (serial_print ends each
# call with CRLF), so the value is the next one.
grep -a -A1 'TESTKERNEL cmdline' "$BUILD/serial.log" | grep -q 'bootline w1-harness debug=0x800'
grep -a 'LOADER config ' "$BUILD/serial.log"

echo "==== smoke: symbolicated panic backtrace ===="
cat "$BUILD/symbolicated.txt"
echo "==== smoke: end ===="
