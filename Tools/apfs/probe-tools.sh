#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What Apple's newfs_apfs and fsck_apfs print and how they exit: options, wrong uses, and a new
# container. It works on disk images that it makes in a new folder, and needs no password.
#
#   probe-tools.sh <new folder>
set -uo pipefail

if [ $# -ne 1 ] || [ "$(uname -s)" != Darwin ]; then
	echo "usage: probe-tools.sh <new folder>, on a Mac" >&2
	exit 2
fi
[ ! -e "$1" ] || {
	echo "probe-tools: $1 exists; every run gets a new folder" >&2
	exit 2
}
mkdir -p "$1" && cd "$1" || exit 1
disk=

run() {
	local status=0
	echo "\$ $*"
	"$@" </dev/null 2>&1 || status=$?
	echo "= exit $status"
}

attach() { # <name> <megabytes>
	mkfile -n "$2m" "$1.raw"
	disk=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$1.raw" | awk 'NR == 1 { print $1 }')
	case $disk in
	/dev/disk[0-9]*) ;;
	*)
		echo "probe-tools: $1 did not attach" >&2
		exit 1
		;;
	esac
}

detach() {
	local tries=0
	until hdiutil detach "$disk" >/dev/null 2>&1; do
		tries=$((tries + 1))
		if [ "$tries" -ge 5 ]; then
			hdiutil detach "$disk" -force
			break
		fi
		sleep 1
	done
	disk=
}
trap '[ -z "$disk" ] || detach' EXIT

sw_vers
for page in newfs_apfs fsck_apfs mount_apfs; do
	echo "== man $page"
	MANWIDTH=100 man "$page" | col -b
done

echo "== without arguments, and wrong ones"
for tool in newfs_apfs fsck_apfs; do
	run "/sbin/$tool"
	run "/sbin/$tool" -Z
	run "/sbin/$tool" /missing
	run "/sbin/$tool" "$PWD"
done

echo "== an empty device"
attach empty 64
run /sbin/fsck_apfs -n "$disk"
run /sbin/fsck_apfs -q "$disk"
detach

echo "== newfs_apfs"
n=0
while read -r options; do
	n=$((n + 1))
	attach "new$n" 64
	# shellcheck disable=SC2086
	run /sbin/newfs_apfs $options "$disk"
	run /sbin/fsck_apfs -n "$disk"
	diskutil list "$disk" 2>/dev/null | grep -i apfs
	detach
done <<'CASES'

-v One
-e -v Exact
-i -v Fold
-b 4096
-b 8192
-b 512
-b 5000
-C
-C -b 4096
-R S -v System
-R D -v Data
-R Z
-r 4194304 -v Reserve
-q 33554432 -v Quota
-s 16777216 -v Size
-s 1g
-q 1048576 -r 4194304
-o bogus
CASES
for size in 1 2 3 4 5 8; do
	echo "== a container of $size MiB"
	attach "size$size" "$size"
	run /sbin/newfs_apfs "$disk"
	detach
done

echo "== a second volume, and a name that is taken"
attach two 64
run /sbin/newfs_apfs -v One "$disk"
container=$(diskutil list "$disk" | awk '/Container/ { print $NF }')
synthetic=$(diskutil apfs list | awk -v d="${disk#/dev/}" '/APFS Container Reference/ { c = $NF } /Physical Store/ && index($0, d) { print c }')
echo "container [$container] synthesized [$synthetic]"
run /sbin/newfs_apfs -A -v Two "$disk"
[ -z "$synthetic" ] || run /sbin/newfs_apfs -A -v Three "/dev/$synthetic"
[ -z "$synthetic" ] || run /sbin/newfs_apfs -A -v One "/dev/$synthetic"

echo "== fsck_apfs options"
for options in "" "-n" "-q" "-y" "-l" "-n -l" "-g -n" "-x -n" "-W -n" "-s -n" "-S -n" "-o -n" "-d -n" "-f -n" "-p" "-n -y" "-E 1 -n"; do
	# shellcheck disable=SC2086
	run /sbin/fsck_apfs $options "$disk"
done
[ -z "$synthetic" ] || run /sbin/fsck_apfs -n "/dev/${synthetic}s1"
[ -z "$synthetic" ] || run /sbin/fsck_apfs -n "/dev/${synthetic}s9"
detach
run /sbin/fsck_apfs -n two.raw

echo "== block 0 cleared, and the newest superblocks"
cp two.raw zero.raw
dd if=/dev/zero of=zero.raw bs=4096 count=1 conv=notrunc 2>/dev/null
disk=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount zero.raw | awk 'NR == 1 { print $1 }')
run /sbin/fsck_apfs -n "$disk"
detach

echo "== the images, for comparison"
for image in new1 new2 new3; do
	shasum -a 256 "$image.raw"
	for block in 0 1 2 3 4; do
		dd if="$image.raw" bs=4096 skip=$block count=1 2>/dev/null | xxd | grep -v ': 0000 0000 0000 0000 0000 0000 0000 0000' | head -60
		echo --
	done
done
exit 0
