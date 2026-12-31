#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot xnu from an APFS volume that Boot/mkapfs wrote: apfs.kext mounts the
# ramdisk as the root, and Tests/boot/apfsroot runs from it as /sbin/launchd and
# checks what the file system answers. Then it restarts the machine, which has to
# unmount the root with everything that was read still in the cache. Once with the
# files stored as they are, once with them compressed as on a macOS system volume,
# the program included.
#
#   smoke-apfs.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. The
# images, apfs/plain.img and apfs/packed.img, and trustcache.img, which lists the
# program (ADR-165), are beside them.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-apfs.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-apfs: $*" >&2
	exit 1
}

# boot ARCH IMAGE PATTERN...: the serial log has to hold each pattern, in order.
boot() {
	local arch=$1 image=$2 collection run timeout
	shift 2
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=300
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=600
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/apfs-$arch-$image file status=0
	from=$(dirname "$collection")
	for file in "$collection" "$from/apfs/$image.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/apfs/$image.img" \
		--trustcache "$from/trustcache.img" \
		--smp "${BOOT_CPUS:-1}" \
		--out "$out" \
		--timeout "$timeout" \
		--until 'MACH Reboot' || status=$?
	[[ -f "$out/serial.log" ]] || fail "$arch, $image: the machine did not start"
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -a -o 'apfsroot: .*FAILED.*' "$out/serial.txt" >&2 || true
	[[ $status = 0 ]] || fail "$arch, $image: the machine did not restart (status $status)"
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			fail "$arch, $image: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	echo "smoke-apfs: $arch, $image: $(grep -ac 'apfsroot: .*: ok$' "$out/serial.txt") checks passed"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	for image in plain packed; do
		compressed='the files are stored as they are'
		[[ $image = plain ]] || compressed='the files are compressed'
		boot "$arch" "$image" \
			'^BSD root: md0,' \
			'^apfsroot: begin$' \
			'^apfsroot: the root is apfs: ok$' \
			"^apfsroot: $compressed\$" \
			'^apfsroot: all checks passed$' \
			'^MACH Reboot$'
	done
done
echo "smoke-apfs: xnu ran from an APFS root ($*)"
