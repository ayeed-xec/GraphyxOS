#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot the x86_64 kernel collection with Tests/boot/machipc as /sbin/launchd.
# It checks the Mach behaviour Libraries/libxpc relies on, and the model in
# Tests/host/libxpc_behaviour copies, against the kernel itself. XNU_KERNELCACHE names
# the collection, MACHIPC_RAMDISK the signed program (Tests/boot/machipc/build.sh)
# and XNU_TRUSTCACHE the static trust cache that lists it (ADR-165).
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-machipc.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

COLLECTION=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
[[ -f "$COLLECTION" ]] || {
	echo "smoke-machipc: no kernel collection at $COLLECTION (set XNU_KERNELCACHE)" >&2
	exit 1
}
RAMDISK=${MACHIPC_RAMDISK:-$ROOT/build/xnu-boot/machipc}
[[ -f "$RAMDISK" ]] || {
	echo "smoke-machipc: no machipc at $RAMDISK (set MACHIPC_RAMDISK)" >&2
	exit 1
}
TRUSTCACHE=${XNU_TRUSTCACHE:-$ROOT/build/xnu-boot/trustcache.img}
[[ -f "$TRUSTCACHE" ]] || {
	echo "smoke-machipc: no static trust cache at $TRUSTCACHE (set XNU_TRUSTCACHE)" >&2
	exit 1
}
command -v qemu-system-x86_64 >/dev/null 2>&1 || {
	echo "smoke-machipc: qemu-system-x86_64 not installed" >&2
	exit 1
}
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
[[ -f "$OVMF_DIR/OVMF_CODE.fd" || -f "$OVMF_DIR/OVMF_CODE_4M.fd" ]] || {
	echo "smoke-machipc: no OVMF firmware in $OVMF_DIR (ovmf package not installed yet)" >&2
	exit 1
}

OUT=$BUILD/boot-machipc
bash "$BOOT/run-xnu.sh" \
	--kernel "$COLLECTION" \
	--ramdisk "$RAMDISK" \
	--trustcache "$TRUSTCACHE" \
	--out "$OUT" \
	--ovmf-dir "$OVMF_DIR" \
	--timeout 300 \
	--until 'machipc: done'

LOG=$OUT/serial.log
tr -d '\000' <"$LOG" >"$OUT/serial.txt"
grep -a -o 'machipc: .*' "$OUT/serial.txt" || true
grep -a -q 'machipc: all checks passed' "$OUT/serial.txt" || {
	echo "smoke-machipc: not every check passed" >&2
	exit 1
}

echo "smoke-machipc: the kernel does what libxpc relies on"
