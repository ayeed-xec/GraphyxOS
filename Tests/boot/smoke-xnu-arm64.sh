#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Wave 2 lane A: the arm64 kernel collection the gates job builds (ADR-172)
# carries the VIRTBOARD DEVELOPMENT kernel, VirtBoardPlatform.kext, Image4.kext,
# Pthread.kext and the pseudo kexts. Under QEMU virt and AAVMF it boots
# past the VIRTBOARD platform expert, mounts the T0 ramdisk as md0 through
# mockfs, starts T0 as /sbin/launchd, and xnu panics on the exit of init with
# the status T0 returned. The smoke checks these markers in order.
#
# The static trust cache (ADR-165 on x86_64, ADR-173 on arm64): the ramdisk
# XNU_ARM64_RAMDISK is T0 ad-hoc signed with 16 KiB pages, and the loader
# publishes XNU_ARM64_TRUSTCACHE, a TCHE image naming T0's cdhash
# (XNU_ARM64_CDHASH, a file; default the ramdisk path plus .cdhash), as
# /chosen/memory-map TrustCache. Image4 checks the build key's signature
# and finds T0's cdhash in the cache at exec. A second boot hands over a copy
# of the cache with one entry byte flipped (XNU_ARM64_TRUSTCACHE_TAMPERED),
# which must be refused before T0 can run. XNU_ARM64_KERNELCACHE names the
# collection.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-arm64.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

need() {
	[[ -f "$2" ]] || {
		echo "smoke-xnu-arm64: no $1 at $2 (set $3)" >&2
		exit 1
	}
}
COLLECTION=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
need "kernel collection" "$COLLECTION" XNU_ARM64_KERNELCACHE
RAMDISK=${XNU_ARM64_RAMDISK:-$ROOT/build/xnu-boot-arm64/launchd}
need "signed T0 ramdisk" "$RAMDISK" XNU_ARM64_RAMDISK
TRUSTCACHE=${XNU_ARM64_TRUSTCACHE:-$(dirname "$RAMDISK")/trustcache.img}
need "static trust cache" "$TRUSTCACHE" XNU_ARM64_TRUSTCACHE
TAMPERED=${XNU_ARM64_TRUSTCACHE_TAMPERED:-$(dirname "$TRUSTCACHE")/trustcache-tampered.img}
need "tampered trust cache" "$TAMPERED" XNU_ARM64_TRUSTCACHE_TAMPERED
CDHASH_FILE=${XNU_ARM64_CDHASH:-$RAMDISK.cdhash}
need "cdhash file" "$CDHASH_FILE" XNU_ARM64_CDHASH
# How many entries the image says it has (Tools/tcsign): one for each signed program
# and library that the boot tests run.
ENTRIES=$(od -An -tu4 -j12 -N4 "$TRUSTCACHE" | tr -d ' ')
read -r CDHASH <"$CDHASH_FILE"
[[ $CDHASH =~ ^[0-9a-f]{40}$ ]] || {
	echo "smoke-xnu-arm64: $CDHASH_FILE does not hold a cdhash" >&2
	exit 1
}
if cmp -s "$TRUSTCACHE" "$TAMPERED"; then
	echo "smoke-xnu-arm64: $TAMPERED is the good trust cache" >&2
	exit 1
fi
command -v qemu-system-aarch64 >/dev/null 2>&1 || {
	echo "smoke-xnu-arm64: qemu-system-aarch64 not installed" >&2
	exit 1
}
AAVMF_DIR=${AAVMF_DIR:-/usr/share/AAVMF}
[[ -f "$AAVMF_DIR/AAVMF_CODE.fd" ]] || {
	echo "smoke-xnu-arm64: no AAVMF firmware in $AAVMF_DIR (qemu-efi-aarch64 not installed)" >&2
	exit 1
}

# boot NAME CACHE UNTIL PATTERN...: boots the collection with the signed T0
# and CACHE, then checks the extended regular expressions in order.
boot() {
	local name=$1 cache=$2 until=$3
	shift 3
	local out=$BUILD/$name
	bash "$BOOT/run-xnu-arm64.sh" \
		--kernel "$COLLECTION" \
		--ramdisk "$RAMDISK" \
		--trustcache "$cache" \
		--out "$out" \
		--aavmf-dir "$AAVMF_DIR" \
		--timeout 600 \
		--until "$until"
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [ -z "$line" ] || [ "$line" -le "$prev" ]; then
			echo "smoke-xnu-arm64: $name: the serial log lacks (or has out of order): $want" >&2
			exit 1
		fi
		prev=$line
	done
	if grep -aq 'unable to find chosen/memory-map' "$out/serial.txt"; then
		echo "smoke-xnu-arm64: $name: xnu did not find /chosen/memory-map" >&2
		exit 1
	fi
}

boot boot-xnu-arm64 "$TRUSTCACHE" 'exit status 42 )' \
	'LOADER trust cache range paddr=0x[0-9a-f]+ length=0x[0-9a-f]+ modules=1' \
	'Darwin Kernel Version 25\.5\.0: .*; GRAPHYX:xnu-12377\.121\.6~1/DEVELOPMENT_ARM64_VIRTBOARD' \
	'Image4: Image4 and AMFI trust cache interfaces registered' \
	'attempting to load 1 external trust cache modules' \
	"Image4: static trust cache loaded: $ENTRIES entries, key id 2, uuid [0-9a-f]{32}" \
	'loaded external trust cache module: 0' \
	'^VirtBoardPlatform: VIRTBOARD board, 1 CPU node\(s\)' \
	'^BSD root: md0,' \
	"Image4: cdhash $CDHASH is in the static trust cache: platform binary" \
	'^t0: exit 42$' \
	'initproc failed to start .*\(signal 0, exit status 42 \)$'

boot tampered "$TAMPERED" 'failed to load static trust cache module: 0' \
	'LOADER trust cache range paddr=0x[0-9a-f]+ length=0x[0-9a-f]+ modules=1' \
	'attempting to load 1 external trust cache modules' \
	'Image4: static trust cache refused: bad signature' \
	'panic.*failed to load static trust cache module: 0'
if grep -aq 't0: begin' "$BUILD/tampered/serial.txt"; then
	echo "smoke-xnu-arm64: tampered: T0 ran with a refused trust cache" >&2
	exit 1
fi

echo "smoke-xnu-arm64: arm64 xnu loaded the static trust cache, ran T0 ($CDHASH) as /sbin/launchd and it exited 42; a tampered cache stopped the boot"
