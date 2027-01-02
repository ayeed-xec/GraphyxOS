#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What Apple's newfs_apfs and fsck_apfs print and how they exit: options, wrong uses, and a new
# container. It works on disk images that it makes in a new folder, and needs no password.
# What Apple's tools answer is recorded, whatever it is. A program of ours that does not build or
# does not come to its end has asked nothing, so that is an error, told at the end.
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
lost=0

run() {
	local status=0
	echo "\$ $*"
	"$@" </dev/null 2>&1 || status=$?
	echo "= exit $status"
}

lose() { # <what did not happen>
	lost=$((lost + 1))
	echo "::error title=probe-tools::$1"
}

number() { # <image> <offset> <bytes>
	od -An -v -tu"$3" -j"$2" -N"$3" "$1" | tr -d ' '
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

# How a new container uses its space. Q.1 has what is in it.
echo "== block sizes and options: the space they use"
n=0
while read -r options; do
	n=$((n + 1))
	attach "layout$n" 64
	# shellcheck disable=SC2086
	run /sbin/newfs_apfs $options "$disk"
	run /sbin/fsck_apfs -n -s "$disk"
	detach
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
detach
run hdiutil attach -imagekey diskimage-class=CRawDiskImage -nobrowse two.raw >two.devices
cat two.devices
container=
while read -r word type _; do
	case $word in /dev/disk*) [ -n "$disk" ] || disk=$word ;; esac
	# The type of a container; its volumes are slices of it.
	case $type in EF57347C-*) container=$word ;; esac
done <two.devices
if [ -n "$container" ]; then
	run /sbin/newfs_apfs -A -v Two "$container"
	run /sbin/newfs_apfs -A -v One "$container"
	run diskutil unmountDisk "$container"
	run /sbin/fsck_apfs -n "$container"
	run /sbin/fsck_apfs -n "${container}s1"
	run /sbin/fsck_apfs -n "${container}s2"
	run /sbin/fsck_apfs -n "${container}s9"
	run diskutil apfs list "$container"
fi

# Descriptor blocks, data blocks, volumes, and the node limits of the two queues.
echo "== the geometry of other block sizes"
while read -r block size; do
	attach "geometry$block-$size" "$size"
	run /sbin/newfs_apfs -b "$block" "$disk"
	detach
	image=geometry$block-$size.raw
	first=$(number "$image" 120 8)
	echo "geometry $image $(number "$image" 104 4) $(number "$image" 108 4) $(number "$image" 180 4)"
	# The space manager, an object of type 5, is among the first of the data blocks.
	for at in 0 1 2 3 4 5 6 7; do
		at=$(((first + at) * block))
		[ "$(number "$image" $((at + 24)) 2)" = 5 ] || continue
		echo "queues $(number "$image" $((at + 224)) 2) $(number "$image" $((at + 264)) 2)"
	done
done <<'SIZES'
8192 128
8192 512
8192 2048
8192 5120
16384 256
16384 2048
16384 5120
65536 512
65536 2048
65536 5120
65536 20480
SIZES

echo "== the hard links of a file"
if clang -std=gnu11 -O1 -o links "$root/Tests/probes/syscall/links/main.c"; then
	mkdir links.dir
	./links links.dir </dev/null 2>&1 || lose "syscall/links ended with $?"
	# The way from link to link is refused to an ordinary user. CI's user needs no password.
	if sudo -n true 2>/dev/null; then
		echo "-- as root"
		mkdir links-root.dir
		sudo -n ./links "$PWD/links-root.dir" </dev/null 2>&1 ||
			lose "syscall/links as root ended with $?"
	fi
else
	lose "syscall/links did not build"
fi

# A container of 64 MiB on a device of 32.
echo "== a container larger than its device"
attach long 64
run /sbin/newfs_apfs -v Long "$disk"
mkdir short.mnt
# The same mount with all of the device there, to compare with.
run /sbin/mount_apfs -o rdonly "$disk" short.mnt
/sbin/umount short.mnt 2>/dev/null
detach
head -c 33554432 long.raw >short.raw
run hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount short.raw >short.devices
cat short.devices
volume=
while read -r word type _; do
	case $word in /dev/disk*) [ -n "$disk" ] || disk=$word ;; esac
	case $type in 41504653-*) volume=$word ;; esac
done <short.devices
if [ -n "$disk" ]; then
	run /sbin/fsck_apfs -n "$disk"
	# Without a container of its own, the device itself is what a mount is asked for.
	for options in rdonly rw; do
		run /sbin/mount_apfs -o "$options" "${volume:-$disk}" short.mnt
		/sbin/umount short.mnt 2>/dev/null
	done
	run /usr/bin/log show --last 1m --style compact --predicate \
		'process == "kernel" AND eventMessage CONTAINS "apfs"' | tail -n 60
	detach
fi

# The role that a letter stands for: the 16 bits at byte 964 of the volume superblock, whose
# magic number is APSB.
echo "== the letters of -R"
for letter in a b c d e f g h i j k l m n o p q r s t u v w x y z \
	A B C D E F G H I J K L M N O P Q R S T U V W X Y Z; do
	attach "role-$(printf %d "'$letter")" 8
	status=0
	/sbin/newfs_apfs -R "$letter" -D "$disk" >/dev/null 2>&1 || status=$?
	detach
	image=role-$(printf %d "'$letter").raw
	role=
	while IFS=: read -r at _; do
		at=$((at - 32))
		role="role $(number "$image" $((at + 964)) 2), features $(number "$image" $((at + 40)) 8)"
	done < <(LC_ALL=C grep -abo APSB "$image")
	echo "$letter: exit $status $role"
done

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
	"$root/Tests/host/apfs_tools/damage.c" "$root"/Kernel/libapfs/src/*.c ||
	lose "the tool that damages images did not build"
for what in files extents volume-omap volume omap map superblock spaceman bitmap-set \
	bitmap-clear field-files field-link-count field-extent-address field-reference-count; do
	echo "== damage to $what"
	./damage files.raw "$what" "damaged-$what.raw" || {
		lose "no image with damage to $what"
		continue
	}
	attached "damaged-$what.raw"
	for options in "-n" "-n -x" "-n -g" "-q" "-y" "-n -E -"; do
		# shellcheck disable=SC2086
		run /sbin/fsck_apfs $options "$disk"
	done
	echo "-- on standard output alone"
	/sbin/fsck_apfs -n "$disk" 2>/dev/null </dev/null
	detach
done
echo "probe-tools: $lost probes did not build or run"
[ "$lost" -eq 0 ]
