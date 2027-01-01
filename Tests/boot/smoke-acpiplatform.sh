#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Wave 2 lane C: the x86_64 kernel collection built by the gates job carries
# ACPIPlatform.kext and the pseudo kexts next to the linked kernel. Under QEMU
# and OVMF the loader maps the collection, xnu matches the platform family and
# starts ACPIPlatform, which parses the tables OVMF publishes and logs the RSDP
# and the MADT CPU count before the boot continues. The run stops once the CPU
# count is logged and fails if the kernel panicked or found no platform driver.
# XNU_KERNELCACHE names the collection here.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-acpiplatform.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

COLLECTION=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
[[ -f "$COLLECTION" ]] || {
	echo "smoke-acpiplatform: no kernel collection at $COLLECTION (set XNU_KERNELCACHE)" >&2
	exit 1
}
command -v qemu-system-x86_64 >/dev/null 2>&1 || {
	echo "smoke-acpiplatform: qemu-system-x86_64 not installed" >&2
	exit 1
}
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
[[ -f "$OVMF_DIR/OVMF_CODE.fd" || -f "$OVMF_DIR/OVMF_CODE_4M.fd" ]] || {
	echo "smoke-acpiplatform: no OVMF firmware in $OVMF_DIR (ovmf package not installed yet)" >&2
	exit 1
}

OUT=$BUILD/boot-acpiplatform
bash "$BOOT/run-xnu.sh" \
	--kernel "$COLLECTION" \
	--out "$OUT" \
	--ovmf-dir "$OVMF_DIR" \
	--timeout 300 \
	--until 'ACPIPlatform: 1 processors'

LOG=$OUT/serial.log
for want in 'LOADER kc hdr=' \
	'Darwin Kernel Version 25\.5\.0: .*; GRAPHYX:xnu-12377\.121\.6~1/RELEASE_X86_64' \
	'ACPIPlatform: RSDP 0x[0-9a-f]+ rev 2, MADT cpus=[1-9]' \
	'ACPIPlatform: 1 processors'; do
	grep -aqE "$want" "$LOG" || {
		echo "smoke-acpiplatform: the serial log does not match: $want" >&2
		exit 1
	}
done
# The run stops at the marker, so a later failure (GAP-39 trust cache) may
# already be in the log; only a panic before the marker fails this check.
tr -d '\000' <"$LOG" >"$OUT/serial.txt"
marker=$(grep -anE 'ACPIPlatform: 1 processors' "$OUT/serial.txt" | head -n 1 | cut -d: -f1 || true)
bad=$(grep -anE 'panic\(|Debugger called|Unable to find driver for this platform' "$OUT/serial.txt" | head -n 1 | cut -d: -f1 || true)
if [ -z "$marker" ] || { [ -n "$bad" ] && [ "$bad" -lt "$marker" ]; }; then
	echo "smoke-acpiplatform: the kernel panicked before ACPIPlatform started" >&2
	exit 1
fi

echo "smoke-acpiplatform: ACPIPlatform started from the collection and logged its ACPI tables"
