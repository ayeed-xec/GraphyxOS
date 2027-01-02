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
#
# Wave 2 lane B (ADR-165): the ramdisk is T0 ad-hoc signed, and the loader
# publishes XNU_TRUSTCACHE, a TCHE image naming T0's cdhash (XNU_CDHASH, a
# file; default the ramdisk path plus .cdhash), as /chosen/memory-map
# TrustCache. xnu's load_static_trust_cache() hands it to Image4, which
# checks the build key's signature, and at exec Image4's code signature
# policy finds T0's cdhash in that static cache before T0 runs.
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
RAMDISK=${XNU_RAMDISK:-$ROOT/build/xnu-boot/launchd}
[[ -f "$RAMDISK" ]] || {
	echo "smoke-xnu: no T0 ramdisk at $RAMDISK (set XNU_RAMDISK)" >&2
	exit 1
}
TRUSTCACHE=${XNU_TRUSTCACHE:-$ROOT/build/xnu-boot/trustcache.img}
[[ -f "$TRUSTCACHE" ]] || {
	echo "smoke-xnu: no static trust cache at $TRUSTCACHE (set XNU_TRUSTCACHE)" >&2
	exit 1
}
CDHASH_FILE=${XNU_CDHASH:-$RAMDISK.cdhash}
[[ -f "$CDHASH_FILE" ]] || {
	echo "smoke-xnu: no cdhash file for the ramdisk at $CDHASH_FILE (set XNU_CDHASH)" >&2
	exit 1
}
# How many entries the image says it has (Tools/tcsign): one for each signed program
# and library that the boot tests run.
ENTRIES=$(od -An -tu4 -j12 -N4 "$TRUSTCACHE" | tr -d ' ')
read -r CDHASH <"$CDHASH_FILE"
[[ $CDHASH =~ ^[0-9a-f]{40}$ ]] || {
	echo "smoke-xnu: $CDHASH_FILE does not hold a cdhash" >&2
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

# One processor as before, and four: xnu registers every MADT CPU, starts the
# application processors and runs T0 on the machine it finds (ADR-360).
for cpus in 1 4; do
	OUT=$BUILD/boot-xnu-$cpus
	bash "$BOOT/run-xnu.sh" \
		--kernel "$COLLECTION" \
		--ramdisk "$RAMDISK" \
		--trustcache "$TRUSTCACHE" \
		--smp "$cpus" \
		--out "$OUT" \
		--ovmf-dir "$OVMF_DIR" \
		--timeout 300 \
		--until 'exit status 42'

	LOG=$OUT/serial.log
	tr -d '\000' <"$LOG" >"$OUT/serial.txt"
	prev=0
	for want in 'LOADER trust cache range paddr=0x[0-9a-f]+ length=0x[0-9a-f]+ modules=1' \
		'Darwin Kernel Version 25\.5\.0: .*; GRAPHYX:xnu-12377\.121\.6~1/RELEASE_X86_64' \
		'Image4: Image4 and AMFI trust cache interfaces registered' \
		"ACPIPlatform: RSDP 0x[0-9a-f]+ rev [0-9]+, MADT cpus=$cpus" \
		"ACPIPlatform: $cpus processors" \
		'attempting to load 1 external trust cache modules' \
		"Image4: static trust cache loaded: $ENTRIES entries, key id 2, uuid [0-9a-f]{32}" \
		'loaded external trust cache module: 0' \
		'BSD root: md0' \
		"Image4: cdhash $CDHASH is in the static trust cache: platform binary" \
		'exit status 42'; do
		line=$(grep -anE "$want" "$OUT/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [ -z "$line" ] || [ "$line" -le "$prev" ]; then
			echo "smoke-xnu: $cpus cpus: the serial log lacks (or has out of order): $want" >&2
			tail -n 30 "$OUT/serial.txt" >&2
			exit 1
		fi
		prev=$line
	done

	if grep -aqE 'unable to find chosen/memory-map|IODeviceTreeAlloc|ml_static_mfree' "$OUT/serial.txt"; then
		echo "smoke-xnu: $cpus cpus: xnu did not find /chosen/memory-map, or faulted freeing the device tree" >&2
		exit 1
	fi
	echo "smoke-xnu: $cpus cpus: xnu loaded the static trust cache, ran T0 ($CDHASH) as /sbin/launchd and it exited 42"
done
