#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What the kernel writes to APFS is there after a restart, and after a power cut (ADR-223).
# An NVMe disk has three partitions: the root, which mkapfs made, a volume of our own newfs_apfs,
# and the first half of another, which no mount may take. xnu boots five times with it. Tests/boot/apfswrite, as /sbin/launchd, tries every
# operation and shuts down; finds its files again, measures, lets several processes work on the
# same names and writes until the machine is stopped without a word; checks what is left; has a
# disk that does not take block 0 of the volume's container, which an unmount alone writes; and one
# that fails every flush. QEMU's blkdebug stands before the image for these. QEMU passes a flush
# on only when something was written since the last one.
# After each start the volumes are read here, outside of the machine: fsck_apfs -n and the
# inspector of the crash tests, which shares no code with it, have to accept them.
#
#   smoke-apfs-write.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. The root,
# apfs/write.img, and trustcache.img, which lists the program (ADR-165), are beside them.
# With APFS_IMAGES the volumes are kept in that new folder, for Tests/boot/apfswrite/macos.sh.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-apfs-write.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-apfs-write: $*" >&2
	exit 1
}

tool() {
	local out=$1
	shift
	clang -std=gnu17 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror -I"$ROOT/Kernel/libapfs/include" \
		-I"$ROOT/Commands/apfs_cmds/common" -I"$ROOT/Commands/apfs_cmds/check" -o "$BUILD/$out" "$@"
}

# accepted ARCH START: both volumes, as the machine left them.
accepted() {
	local arch=$1 start=$2 name image
	"$BUILD/image" split "$BUILD/$arch.raw" "$BUILD/$arch-root-$start.raw" "$BUILD/$arch-volume-$start.raw"
	for name in root volume; do
		image=$BUILD/$arch-$name-$start.raw
		"$BUILD/fsck_apfs" -n "$image" >"$image.fsck" 2>&1 || {
			cat "$image.fsck" >&2
			fail "$arch: fsck_apfs -n rejects the $name after start $start"
		}
		"$BUILD/inspected" "$image" || fail "$arch: the inspector rejects the $name after start $start"
		if [[ -n "${APFS_IMAGES:-}" && "$start" = [13] ]]; then
			mkdir -p "$APFS_IMAGES"
			gzip -1 <"$image" >"$APFS_IMAGES/$arch-$name-$start.raw.gz"
		fi
	done
}

# boot ARCH START UNTIL PATTERN...: the serial log has to hold each pattern, in order.
boot() {
	local arch=$1 start=$2 until=$3 collection run timeout
	local machine=()
	shift 3
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=900
		machine=(--smp 4)
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=1200
		machine=(--smp 4 --cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/apfs-write-$arch-$start file
	from=$(dirname "$collection")
	for file in "$collection" "$from/apfs/write.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	if [[ "$start" = 1 ]]; then
		truncate -s 512M "$BUILD/$arch-new.raw"
		"$BUILD/newfs_apfs" -v Written "$BUILD/$arch-new.raw"
		truncate -s 64M "$BUILD/$arch-short.raw"
		"$BUILD/newfs_apfs" -v Short "$BUILD/$arch-short.raw"
		truncate -s 32M "$BUILD/$arch-short.raw"
		"$BUILD/image" join "$BUILD/$arch.raw" "$from/apfs/write.img" "$BUILD/$arch-new.raw" \
			"$BUILD/$arch-short.raw"
	fi
	local disk=(--disk "$BUILD/$arch.raw") broken=""
	local fault=""
	case $start in
	# The second entry of the partition table says where its container begins, in sectors.
	4) fault="iotype = \"write\"\nsector = \"$(od -An -tu8 -j $((2 * 512 + 128 + 32)) -N8 "$BUILD/$arch.raw" | tr -d ' ')\"" ;;
	5) fault='iotype = "flush"' ;;
	esac
	if [[ -n "$fault" ]]; then
		printf '[inject-error]\nevent = "none"\n%b\nerrno = "5"\n' "$fault" >"$BUILD/$arch-$start.blkdebug"
		disk=()
		broken="-drive if=none,id=nvme0,format=raw,file=blkdebug:$BUILD/$arch-$start.blkdebug:$BUILD/$arch.raw"
		broken+=" -device nvme,drive=nvme0,serial=nvme0"
	fi
	QEMU_ARGS="${QEMU_ARGS:-} $broken" bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--trustcache "$from/trustcache.img" \
		"${disk[@]+"${disk[@]}"}" \
		--boot-args "debug=0x14e serial=3 -v keepsyms=1 -noprogress ml-timeout-global-scale=20 rd=disk0s1 authenticated-root=0" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until "$until"
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aE '^apfswrite: (.*FAILED|speed)' "$out/serial.txt" || true
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			fail "$arch, start $start: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	echo "smoke-apfs-write: $arch, start $start: $(grep -acE '^apfswrite: .*: ok$' "$out/serial.txt") checks passed"
	accepted "$arch" "$start"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
[[ -z "${APFS_IMAGES:-}" || ! -e "$APFS_IMAGES" ]] || fail "$APFS_IMAGES is there already"
commands=$ROOT/Commands/apfs_cmds
library=("$ROOT"/Kernel/libapfs/src/*.c)
tool image "$ROOT/Tests/boot/apfswrite/image.c"
tool newfs_apfs "$commands"/{newfs_apfs,common}/*.c "${library[@]}"
tool fsck_apfs "$commands"/{fsck_apfs,check,common}/*.c "${library[@]}"
tool inspected "$ROOT/Tests/host/apfs_tools/inspected.c" "$ROOT/Tests/host/apfs_crash/inspect.c" "${library[@]}"
for arch in "$@"; do
	boot "$arch" 1 'MACH Reboot' \
		'^apfswrite: start 1$' \
		'apfs: the container has 16384 blocks and its device ends before them' \
		'^apfswrite: and for writing: ok$' \
		'^apfswrite: all checks passed$' \
		'^MACH Reboot$'
	boot "$arch" 2 'apfswrite: now the power goes' \
		'^apfswrite: start 2$' \
		'^apfswrite: all checks passed$' \
		'^apfswrite: now the power goes$'
	boot "$arch" 3 'MACH Reboot' \
		'^apfswrite: start 3$' \
		'^apfswrite: all checks passed$' \
		'^MACH Reboot$'
	for start in 4 5; do
		boot "$arch" "$start" 'MACH Reboot' \
			"^apfswrite: start $start\$" \
			'^apfswrite: all checks passed$' \
			'^MACH Reboot$'
	done
done
echo "smoke-apfs-write: files outlived a restart and a power cut ($*)"
