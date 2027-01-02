#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test of the loader's FDT reader and VIRTBOARD Apple device tree builder
# (design-arm64-board.md S3): QEMU dumps the virt machine's DTB with the
# options Boot/run-xnu-arm64.sh boots with, and fdt-adt.c checks what the
# loader makes of it.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/fdt-adt.XXXXXX")

command -v qemu-system-aarch64 >/dev/null 2>&1 || {
	echo "fdt-adt: qemu-system-aarch64 not installed" >&2
	exit 1
}
# The machine options of Boot/run-xnu-arm64.sh (design 4.5), RAM 2 GiB. The 18
# processors are two clusters.
for smp in 1 8 18; do
	qemu-system-aarch64 -machine "virt,gic-version=3,virtualization=off,secure=off,acpi=off,dumpdtb=$WORK/virt-smp$smp.dtb" \
		-cpu max -smp "$smp" -m 2048 -display none >"$WORK/qemu-smp$smp.log" 2>&1 || true
	[[ -s "$WORK/virt-smp$smp.dtb" ]] || {
		echo "fdt-adt: QEMU dumped no DTB for $smp CPUs: $(cat "$WORK/qemu-smp$smp.log")" >&2
		exit 1
	}
done

clang -O1 -g -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-I"$ROOT/Boot/loader" -I"$ROOT/Boot/include" \
	-o "$WORK/fdt-adt" \
	"$ROOT/Tests/boot/fdt-adt.c" "$ROOT/Boot/loader/fdt.c" "$ROOT/Boot/loader/adt-arm64.c" \
	"$ROOT/Boot/loader/pci.c" "$ROOT/Boot/loader/nvram.c" \
	"$ROOT/Boot/loader/dtree.c"

"$WORK/fdt-adt" "$WORK/virt-smp1.dtb" "$WORK/virt-smp8.dtb" "$WORK/virt-smp18.dtb"
