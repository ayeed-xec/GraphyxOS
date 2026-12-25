#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Wave 2 lane D: the x86_64 kernel collection built by the gates job carries
# the linked xnu, ACPIPlatform.kext, Image4.kext, Pthread.kext and the
# pseudo kexts. Under QEMU and OVMF it boots past the ACPI platform expert, the
# trust cache runtime and pthread_init, mounts the T0 ramdisk as md0 through
# mockfs, starts T0 as /sbin/launchd, and xnu panics on the exit of init with
# the status T0 returned. The smoke checks these markers in order. XNU_KERNELCACHE names the
# collection and XNU_RAMDISK the T0 image.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

COLLECTION=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
[[ -f "$COLLECTION" ]] || {
	echo "smoke-xnu: no kernel collection at $COLLECTION (set XNU_KERNELCACHE)" >&2
	exit 1
}
RAMDISK=${XNU_RAMDISK:-$ROOT/build/xnu-boot/t0/t0-x86_64}
[[ -f "$RAMDISK" ]] || {
	echo "smoke-xnu: no T0 ramdisk at $RAMDISK (set XNU_RAMDISK)" >&2
	exit 1
}
command -v qemu-system-x86_64 >/dev/null 2>&1 || {
	echo "smoke-xnu: qemu-system-x86_64 not installed" >&2
	exit 1
}
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
[[ -f "$OVMF_DIR/OVMF_CODE.fd" || -f "$OVMF_DIR/OVMF_CODE_4M.fd" ]] || {
	echo "smoke-xnu: no OVMF firmware in $OVMF_DIR (ovmf package not installed yet)" >&2
	exit 1
}

OUT=$BUILD/boot-xnu
bash "$BOOT/run-xnu.sh" \
	--kernel "$COLLECTION" \
	--ramdisk "$RAMDISK" \
	--out "$OUT" \
	--ovmf-dir "$OVMF_DIR" \
	--timeout 300 \
	--until 'exit status 42'

LOG=$OUT/serial.log
tr -d '\000' <"$LOG" >"$OUT/serial.txt"
prev=0
for want in 'Darwin Kernel Version 12377\.121\.6' \
	'ACPIPlatform: RSDP 0x[0-9a-f]+ rev [0-9]+, MADT cpus=1' \
	'BSD root: md0' \
	'exit status 42'; do
	line=$(grep -anE "$want" "$OUT/serial.txt" | head -n 1 | cut -d: -f1 || true)
	if [ -z "$line" ] || [ "$line" -le "$prev" ]; then
		echo "smoke-xnu: the serial log lacks (or has out of order): $want" >&2
		exit 1
	fi
	prev=$line
done

echo "smoke-xnu: xnu booted to T0 as /sbin/launchd and it exited 42"
