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
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-arm64.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

command -v qemu-system-aarch64 >/dev/null || {
	echo "smoke: qemu-system-aarch64 not installed (apt-get install qemu-system-arm qemu-efi-aarch64)" >&2
	exit 1
}
AAVMF_DIR=${AAVMF_DIR:-/usr/share/qemu-efi-aarch64}
AAVMF_CODE=${AAVMF_CODE:-$AAVMF_DIR/QEMU_EFI.fd}
[[ -f "$AAVMF_CODE" ]] || {
	echo "smoke: AAVMF firmware not found at $AAVMF_CODE (apt-get install qemu-efi-aarch64)" >&2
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
	--loader "$KDIR/BOOTAA64.EFI" \
	--test-kernel "$KDIR/testkernel-a64.elf" \
	--aavmf-dir "$AAVMF_DIR" \
	--boot-name BOOTAA64.EFI \
	--output "$BUILD/esp-a64.img"
bash "$BOOT/run-arm64.sh" \
	--image "$BUILD/esp-a64.img" \
	--log "$BUILD/serial-a64.log" \
	--aavmf "$AAVMF_CODE"
bash "$BOOT/run-arm64.sh" \
	--image "$BUILD/esp-a64.img" \
	--log "$BUILD/serial-a64-el2.log" \
	--aavmf "$AAVMF_CODE" \
	--el2
bash "$BOOT/symbolicate.sh" \
	--log "$BUILD/serial-a64.log" \
	--elf "$KDIR/testkernel-a64.elf" \
	--out "$BUILD/symbolicated-a64.txt" \
	--expect-frames "kmain probe_layer1 probe_layer2 probe_layer3"

echo "==== smoke: symbolicated panic backtrace ===="
cat "$BUILD/symbolicated-a64.txt"
echo "==== smoke: end ===="

# WP1.10: the same kernel inside a boot collection must boot identically, so the
# arm64 form of the writer, the loader's fileset walk and the member relocation
# are checked on the arch they will run on.
command -v cargo >/dev/null || {
	echo "smoke: cargo not installed (kernelcache is built from Tools/kernelcache)" >&2
	exit 1
}
KC_BIN=$BUILD/kernelcache
cargo build -q --manifest-path "$ROOT/Tools/kernelcache/Cargo.toml" --target-dir "$BUILD/cargo"
cp "$BUILD/cargo/debug/kernelcache" "$KC_BIN"
"$KC_BIN" -o "$BUILD/collection-a64" \
	"$KDIR/testkernel-macho-a64" "$KDIR/testkext-macho-a64"
bash "$BOOT/image.sh" \
	--loader "$KDIR/BOOTAA64.EFI" \
	--kernelcache "$BUILD/collection-a64" \
	--aavmf-dir "$AAVMF_DIR" \
	--boot-name BOOTAA64.EFI \
	--output "$BUILD/esp-a64-collection.img"
bash "$BOOT/run-arm64.sh" \
	--image "$BUILD/esp-a64-collection.img" \
	--log "$BUILD/serial-a64-collection.log" \
	--aavmf "$AAVMF_CODE"
grep -a 'LOADER kernel \\system\\kernelcache' "$BUILD/serial-a64-collection.log"
grep -a 'LOADER fileset com.apple.kernel' "$BUILD/serial-a64-collection.log"
grep -a 'LOADER fileset kexts=0x00000001' "$BUILD/serial-a64-collection.log"
grep -a 'TESTKERNEL handoff-ok' "$BUILD/serial-a64-collection.log"
echo "smoke-arm64: kernel collection booted"

# S04: boot_args.Video on the arm64 layout comes from the firmware's GOP. AAVMF
# has no driver for a PCI stdvga, so the headless runs above can only show the
# empty case; ramfb is the display device it does drive, and the mode it
# publishes must reach the kernel intact.
QEMU_DEVICE=ramfb bash "$BOOT/run-arm64.sh" \
	--image "$BUILD/esp-a64.img" \
	--log "$BUILD/serial-a64-gop.log" \
	--aavmf "$AAVMF_CODE"
grep -a 'LOADER video width=' "$BUILD/serial-a64-gop.log"
grep -a 'TESTKERNEL handoff-ok' "$BUILD/serial-a64-gop.log"
grep -a 'LOADER video none' "$BUILD/serial-a64.log"
echo "smoke-arm64: boot_args.Video is the firmware's GOP mode"
