#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# Writes only into the directory build.sh made (AGENTS.md); noclobber (-C)
# makes any redirect onto an existing file fail instead of truncating it.
set -C
BUILD=${BOOT_BUILD_DIR:?set BOOT_BUILD_DIR to the directory build.sh printed}

AAVMF_DIR=${AAVMF_DIR:-/usr/share/qemu-efi-aarch64}
AAVMF_CODE=${AAVMF_CODE:-$AAVMF_DIR/QEMU_EFI.fd}
IMAGE="$BUILD/esp-a64.img"
LOG="$BUILD/serial-a64.log"
MEM=1024
TIMEOUT=90
# QEMU virt starts the firmware at EL1 unless virtualization is on, which
# starts it at EL2 (WP1.2). Both are booted by smoke-arm64.sh.
MACHINE=virt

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
	--aavmf)
		AAVMF_CODE="$2"
		shift 2
		;;
	--timeout)
		TIMEOUT="$2"
		shift 2
		;;
	--el2)
		MACHINE=virt,virtualization=on
		shift
		;;
	*)
		echo "usage: run-arm64.sh [--image FILE] [--log FILE] [--aavmf FILE] [--timeout SECONDS] [--el2]" >&2
		exit 2
		;;
	esac
done

command -v qemu-system-aarch64 >/dev/null || {
	echo "run-arm64.sh: qemu-system-aarch64 not installed" >&2
	exit 1
}
[[ -f "$AAVMF_CODE" ]] || {
	echo "run-arm64.sh: AAVMF firmware not found at $AAVMF_CODE" >&2
	exit 1
}
[[ -f "$IMAGE" ]] || {
	echo "run-arm64.sh: disk image not found at $IMAGE" >&2
	exit 1
}

# The firmware files are named after the log, so runs that share one
# BOOT_BUILD_DIR (one per smoke) do not collide.
CODE="${LOG%.log}-aavmf-code.fd"
VARS="${LOG%.log}-aavmf-vars.fd"
[[ ! -e "$CODE" ]] || {
	echo "run-arm64.sh: $CODE exists; use a fresh BOOT_BUILD_DIR" >&2
	exit 1
}
[[ ! -e "$VARS" ]] || {
	echo "run-arm64.sh: $VARS exists; use a fresh BOOT_BUILD_DIR" >&2
	exit 1
}
cp "$AAVMF_CODE" "$CODE"
truncate -s 64M "$CODE"
truncate -s 64M "$VARS"

: >"$LOG"
STATUS=0
DISPLAY_ARGS=(-display none -vga "${QEMU_VGA:-none}")
if [[ -n "${QEMU_DEVICE:-}" ]]; then
	DISPLAY_ARGS+=(-device "$QEMU_DEVICE")
fi
# A QEMU that is run from the tree it was built in looks for its ROMs (the
# efi-virtio.rom of a virtio-net device, for one) where it would be installed, and
# finds none. QEMU_DATA_DIR names the folder that holds them, as its -L does.
QEMU_DATA=()
if [[ -n "${QEMU_DATA_DIR:-}" ]]; then
	QEMU_DATA=(-L "$QEMU_DATA_DIR")
fi
timeout --foreground "$TIMEOUT" qemu-system-aarch64 \
	${QEMU_DATA[@]+"${QEMU_DATA[@]}"} \
	-machine "$MACHINE" \
	-cpu cortex-a57 \
	-m "$MEM" \
	"${DISPLAY_ARGS[@]}" \
	-monitor none \
	-no-reboot \
	-serial "file:$LOG" \
	-drive "if=pflash,format=raw,readonly=on,file=$CODE" \
	-drive "if=pflash,format=raw,file=$VARS" \
	-drive "if=none,file=$IMAGE,format=raw,id=hd0" \
	-device virtio-blk-pci,drive=hd0 >/dev/null 2>&1 || STATUS=$?

bash "$ROOT/expect-probe.sh" "$LOG" "run-arm64.sh (qemu status $STATUS)" \
	revision-version-physbase-memsize-topofkerneldata-dt-el1-mmuoff-cnt-fp
