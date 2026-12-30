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
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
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
	disk=
	read -r disk _ < <(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount "$1.raw")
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

# What a new container and its volume hold, beyond what new1 to new3 show below.
echo "== block sizes and options, for their structures"
n=0
while read -r options; do
	n=$((n + 1))
	attach "layout$n" 64
	# shellcheck disable=SC2086
	run /sbin/newfs_apfs $options "$disk"
	run /sbin/fsck_apfs -n -s "$disk"
	detach
	while IFS= read -r line; do
		echo "layout$n.raw.bz2: $line"
	done < <(bzip2 -9 <"layout$n.raw" | base64 | fold -w 200)
done <<'CASES'
-v Plain
-b 8192 -v Blocks8
-b 16384 -v Blocks16
-b 65536 -v Blocks64
-o conformance -v Conformance
-D -R D -v Data
-C
CASES

echo "== small containers: checked and mounted"
for size in 1 2 3 4 5; do
	attach "small$size" "$size"
	run /sbin/newfs_apfs -v "Small$size" "$disk"
	run /sbin/fsck_apfs -n "$disk"
	detach
	run hdiutil attach -imagekey diskimage-class=CRawDiskImage -nobrowse "small$size.raw" >"small$size.devices"
	cat "small$size.devices"
	while read -r word _; do
		case $word in /dev/disk*) [ -n "$disk" ] || disk=$word ;; esac
	done <"small$size.devices"
	[ -z "$disk" ] || run ls -lan "/Volumes/Small$size"
	[ -z "$disk" ] || detach
done

echo "== a second volume, and a name that is taken"
attach two 64
run /sbin/newfs_apfs -v One "$disk"
sleep 2
container=
while read -r line; do
	case $line in *Container*disk*) [ -n "$container" ] || container=disk${line##*disk} ;; esac
done < <(diskutil list "$disk")
container=${container%% *}
echo "container [$container]"
if [ -n "$container" ]; then
	run /sbin/newfs_apfs -A -v Two "/dev/$container"
	run /sbin/newfs_apfs -A -v One "/dev/$container"
	run /sbin/fsck_apfs -n "/dev/${container}"
	run /sbin/fsck_apfs -n "/dev/${container}s1"
	run /sbin/fsck_apfs -n "/dev/${container}s9"
	run diskutil apfs list "$container"
fi

echo "== fsck_apfs options"
for options in "" "-n" "-q" "-y" "-l" "-n -l" "-g -n" "-x -n" "-W -n" "-s -n" "-S -n" "-o -n" "-d -n" "-f -n" "-p" "-n -y" "-E - -n"; do
	# shellcheck disable=SC2086
	run /sbin/fsck_apfs $options "$disk"
done
detach
run /sbin/fsck_apfs -n two.raw

# A volume with files, and what is said of a damaged one, in every form.
echo "== files"
attach files 64
run /sbin/newfs_apfs -v Files "$disk"
detach
if hdiutil attach -imagekey diskimage-class=CRawDiskImage -nobrowse files.raw >files.devices; then
	read -r disk _ <files.devices
	at=/Volumes/Files
	mkdir "$at/folder"
	for i in 1 2 3 4 5 6 7 8 9; do mkfile "${i}00k" "$at/folder/$i"; done
	ls -lan "$at"
	detach
fi
attached() { # <image>
	read -r disk _ < <(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount -readonly "$1")
}
attached files.raw
run /sbin/fsck_apfs -n -s "$disk"
detach
# The damage that Tests/host/apfs_tools compares, in every form of the output.
clang -std=gnu11 -O1 -I"$root/Kernel/libapfs/include" -o damage \
	"$root/Tests/host/apfs_tools/damage.c" "$root"/Kernel/libapfs/src/*.c
for what in files extents volume-omap volume omap map superblock spaceman bitmap-set \
	bitmap-clear field-files field-link-count field-extent-address field-reference-count; do
	echo "== damage to $what"
	./damage files.raw "$what" "damaged-$what.raw" || continue
	attached "damaged-$what.raw"
	for options in "-n" "-n -x" "-n -g" "-q" "-y" "-n -E -"; do
		# shellcheck disable=SC2086
		run /sbin/fsck_apfs $options "$disk"
	done
	echo "-- on standard output alone"
	/sbin/fsck_apfs -n "$disk" 2>/dev/null </dev/null
	detach
done
exit 0
