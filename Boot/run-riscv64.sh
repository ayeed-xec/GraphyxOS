#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# Writes only into the directory build.sh made (AGENTS.md); noclobber (-C)
# makes any redirect onto an existing file fail instead of truncating it.
set -C
BUILD=${BOOT_BUILD_DIR:?set BOOT_BUILD_DIR to the directory build.sh printed}

RISCV_EFI_DIR=${RISCV_EFI_DIR:-/usr/share/qemu-efi-riscv64}
RISCV_CODE=${RISCV_CODE:-$RISCV_EFI_DIR/RISCV_VIRT_CODE.fd}
RISCV_VARS=${RISCV_VARS:-$RISCV_EFI_DIR/RISCV_VIRT_VARS.fd}
OPENBSI_FW=/usr/lib/riscv64-linux-gnu/opensbi/generic/fw_dynamic.bin
IMAGE="$BUILD/esp-r64.img"
LOG="$BUILD/serial-r64.log"
MEM=1024
TIMEOUT=90

while [[ $# -gt 0 ]]; do
	case "$1" in
	--image)
		IMAGE="$2"
		shift 2
		;;
	--log)
		LOG="$2"
		shift 2
		;;
	--opensbi)
		OPENBSI_FW="$2"
		shift 2
		;;
	--timeout)
		TIMEOUT="$2"
		shift 2
		;;
	*)
		echo "usage: run-riscv64.sh [--image FILE] [--log FILE] [--opensbi FILE] [--timeout SECONDS]" >&2
		exit 2
		;;
	esac
done

command -v qemu-system-riscv64 >/dev/null || {
	echo "run-riscv64.sh: qemu-system-riscv64 not installed" >&2
	exit 1
}
[[ -f "$RISCV_CODE" ]] || {
	echo "run-riscv64.sh: edk2 riscv64 firmware not found at $RISCV_CODE" >&2
	exit 1
}
[[ -f "$RISCV_VARS" ]] || {
	echo "run-riscv64.sh: edk2 riscv64 variable store not found at $RISCV_VARS" >&2
	exit 1
}
[[ -f "$OPENBSI_FW" ]] || {
	echo "run-riscv64.sh: OpenSBI firmware not found at $OPENBSI_FW (apt-get install opensbi)" >&2
	exit 1
}
[[ -f "$IMAGE" ]] || {
	echo "run-riscv64.sh: disk image not found at $IMAGE" >&2
	exit 1
}

# The firmware writes its variable store; give it a copy, not the system file.
VARS="${LOG%.log}-riscv-vars.fd"
[[ ! -e "$VARS" ]] || {
	echo "run-riscv64.sh: $VARS exists; use a fresh BOOT_BUILD_DIR" >&2
	exit 1
}
cp "$RISCV_VARS" "$VARS"

: >"$LOG"
STATUS=0
# A QEMU that is run from the tree it was built in looks for its ROMs (the
# efi-virtio.rom of a virtio-net device, for one) where it would be installed, and
# finds none. QEMU_DATA_DIR names the folder that holds them, as its -L does.
QEMU_DATA=()
if [[ -n "${QEMU_DATA_DIR:-}" ]]; then
	QEMU_DATA=(-L "$QEMU_DATA_DIR")
fi
timeout --foreground "$TIMEOUT" qemu-system-riscv64 \
	${QEMU_DATA[@]+"${QEMU_DATA[@]}"} \
	-machine virt \
	-cpu rv64 \
	-smp 1 \
	-m "$MEM" \
	-display none \
	-vga none \
	-monitor none \
	-no-reboot \
	-serial "file:$LOG" \
	-bios "$OPENBSI_FW" \
	-drive "if=pflash,format=raw,readonly=on,file=$RISCV_CODE" \
	-drive "if=pflash,format=raw,file=$VARS" \
	-drive "if=none,file=$IMAGE,format=raw,id=hd0" \
	-device virtio-blk-pci,drive=hd0 >/dev/null 2>&1 || STATUS=$?

bash "$ROOT/expect-probe.sh" "$LOG" "run-riscv64.sh (qemu status $STATUS)" \
	revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci
