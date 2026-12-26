#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Wave 2 lane B (ADR-165): what the static trust cache must refuse, booted the
# way Tests/boot/smoke-xnu.sh boots the collection the gates job built.
#
#   tampered  XNU_TRUSTCACHE_TAMPERED is the build's trust cache with one
#             entry byte changed. Image4 refuses its signature, and xnu
#             panics because a static trust cache module did not load
#             (bsd/kern/kern_trustcache.c, load_static_trust_cache).
#   unknown   XNU_RAMDISK_UNKNOWN is T0 signed under another identifier, so its
#             cdhash (XNU_CDHASH_UNKNOWN, a file) is in no trust cache. The good
#             cache loads, Image4's code signature policy refuses the
#             signature and then the exec; xnu kills pid 1 with the exec
#             reason "security policy" (namespace 9 = OS_REASON_EXEC, code 8 =
#             EXEC_EXIT_REASON_SECURITY_POLICY, bsd/sys/reason.h) and
#             panics; T0 never runs, so the log never shows "exit status 42".
#   unsigned  XNU_RAMDISK_UNSIGNED is T0 as linked, with no code signature.
#             It never reaches the signature check; the exec check refuses it.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-trustcache.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

need() {
	[[ -f "$2" ]] || {
		echo "smoke-xnu-trustcache: no $1 at $2 (set $3)" >&2
		exit 1
	}
}
COLLECTION=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
need "kernel collection" "$COLLECTION" XNU_KERNELCACHE
RAMDISK=${XNU_RAMDISK:-$ROOT/build/xnu-boot/launchd}
need "T0 ramdisk" "$RAMDISK" XNU_RAMDISK
TRUSTCACHE=${XNU_TRUSTCACHE:-$ROOT/build/xnu-boot/trustcache.img}
need "static trust cache" "$TRUSTCACHE" XNU_TRUSTCACHE
TAMPERED=${XNU_TRUSTCACHE_TAMPERED:-$(dirname "$TRUSTCACHE")/trustcache-tampered.img}
need "tampered trust cache" "$TAMPERED" XNU_TRUSTCACHE_TAMPERED
UNKNOWN=${XNU_RAMDISK_UNKNOWN:-$(dirname "$RAMDISK")/launchd-unknown}
need "T0 signed outside the cache" "$UNKNOWN" XNU_RAMDISK_UNKNOWN
UNKNOWN_CDHASH_FILE=${XNU_CDHASH_UNKNOWN:-$UNKNOWN.cdhash}
need "cdhash file" "$UNKNOWN_CDHASH_FILE" XNU_CDHASH_UNKNOWN
UNSIGNED=${XNU_RAMDISK_UNSIGNED:-$(dirname "$RAMDISK")/t0/t0-x86_64}
need "unsigned T0" "$UNSIGNED" XNU_RAMDISK_UNSIGNED
# How many entries the image says it has (Tools/tcsign): one for each signed program
# and library that the boot tests run.
ENTRIES=$(od -An -tu4 -j12 -N4 "$TRUSTCACHE" | tr -d ' ')
read -r UNKNOWN_CDHASH <"$UNKNOWN_CDHASH_FILE"
[[ $UNKNOWN_CDHASH =~ ^[0-9a-f]{40}$ ]] || {
	echo "smoke-xnu-trustcache: $UNKNOWN_CDHASH_FILE does not hold a cdhash" >&2
	exit 1
}
if cmp -s "$TRUSTCACHE" "$TAMPERED"; then
	echo "smoke-xnu-trustcache: $TAMPERED is the good trust cache" >&2
	exit 1
fi
command -v qemu-system-x86_64 >/dev/null 2>&1 || {
	echo "smoke-xnu-trustcache: qemu-system-x86_64 not installed" >&2
	exit 1
}
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}

# boot <name> <ramdisk> <trust cache> <until> <marker>...: the markers must be
# in the serial log in this order, and "exit status 42" must not be.
boot() {
	local name=$1 ramdisk=$2 cache=$3 until=$4
	shift 4
	local out=$BUILD/$name
	bash "$BOOT/run-xnu.sh" \
		--kernel "$COLLECTION" \
		--ramdisk "$ramdisk" \
		--trustcache "$cache" \
		--out "$out" \
		--ovmf-dir "$OVMF_DIR" \
		--timeout 300 \
		--until "$until"
	tr -d '\000' <"$out/serial.log" >"$out/serial.txt"
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [ -z "$line" ] || [ "$line" -le "$prev" ]; then
			echo "smoke-xnu-trustcache: $name: the serial log lacks (or has out of order): $want" >&2
			exit 1
		fi
		prev=$line
	done
	if grep -aqE 'IODeviceTreeAlloc|ml_static_mfree' "$out/serial.txt"; then
		echo "smoke-xnu-trustcache: $name: xnu faulted freeing the device tree" >&2
		exit 1
	fi
	if grep -aq 'exit status 42' "$out/serial.txt"; then
		echo "smoke-xnu-trustcache: $name: T0 ran and exited 42" >&2
		exit 1
	fi
}

boot tampered "$RAMDISK" "$TAMPERED" 'failed to load static trust cache module: 0' \
	'LOADER trust cache range paddr=0x[0-9a-f]+ length=0x[0-9a-f]+ modules=1' \
	'attempting to load 1 external trust cache modules' \
	'Image4: static trust cache refused: bad signature' \
	'unable to load trust cache module: 0 \(TCReturn: 0x03 \| 0x06 \| 9\)' \
	'panic.*failed to load static trust cache module: 0'

boot unknown "$UNKNOWN" "$TRUSTCACHE" 'unexpected SIGKILL of launchd' \
	"Image4: static trust cache loaded: $ENTRIES entries, key id 2" \
	'loaded external trust cache module: 0' \
	'BSD root: md0' \
	"Image4: cdhash $UNKNOWN_CDHASH is in no trust cache: refused" \
	'Image4: exec of launchd refused: no accepted code signature' \
	'panic.*unexpected SIGKILL of launchd .*namespace 9 code 0x8'

boot unsigned "$UNSIGNED" "$TRUSTCACHE" 'unexpected SIGKILL of launchd' \
	"Image4: static trust cache loaded: $ENTRIES entries, key id 2" \
	'BSD root: md0' \
	'Image4: exec of launchd refused: no accepted code signature' \
	'panic.*unexpected SIGKILL of launchd .*namespace 9 code 0x8'
if grep -aq 'Image4: cdhash' "$BUILD/unsigned/serial.txt"; then
	echo "smoke-xnu-trustcache: unsigned: an unsigned T0 reached the signature check" >&2
	exit 1
fi

echo "smoke-xnu-trustcache: a tampered static trust cache, a T0 outside it and an unsigned T0 were all refused"
