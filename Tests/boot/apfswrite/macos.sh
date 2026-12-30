#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What macOS says to the volumes that our kernel wrote: Apple's fsck_apfs has nothing to say
# against them, and macOS mounts them with the files that apfswrite made and checks in its own
# starts. For a Mac, with sudo: the files have owners.
#
#   macos.sh <folder that Tests/boot/smoke-apfs-write.sh kept> <new folder>
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
[ $# -eq 2 ] || {
	echo "usage: macos.sh <folder with images> <new folder>" >&2
	exit 2
}
mkdir -p "$(dirname "$2")"
mkdir "$2"
images=$1
dir=$(cd "$2" && pwd)
# suite.sh reads it.
# shellcheck disable=SC2034
suite=apfswrite
# shellcheck source=/dev/null
. "$root/Tests/host/apfs_core/suite.sh"

clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-function -DON_MACOS -o "$dir/check" \
	"$root/Tests/boot/t0/start.S" "$root/Tests/boot/apfsroot/traps.S" \
	"$root/Tests/boot/apfswrite/apfswrite.c"

# files <image>: the program looks at the mounted volume.
files() {
	local tag device at rc=0
	tag=$(basename "$1" .raw)
	at=$dir/$tag.mnt
	mkdir "$at"
	sudo hdiutil attach -readonly -nobrowse -owners on -mountpoint "$at" \
		-imagekey diskimage-class=CRawDiskImage "$1" | tee "$dir/$tag.mount"
	read -r device _ <"$dir/$tag.mount"
	(cd "$at" && sudo "$dir/check") || rc=$?
	sudo hdiutil detach "$device" >/dev/null || true
	return "$rc"
}

# When macOS moves the time of the last read, on the volume that this runs on. It judges nothing:
# our kernel has a rule of its own until this is known (ADR-223).
access_times() {
	local d=$dir/access name now
	mkdir -p "$d/folder"
	for name in older newer yesterday; do echo contents >"$d/$name"; done
	touch -m -t 202001020000 "$d"/{older,newer,yesterday}
	touch -a -t 202001010000 "$d/older"
	touch -a -t 202001030000 "$d/newer"
	touch -a -t "$(date -v-25H +%Y%m%d%H%M)" "$d/yesterday"
	touch -a -t 202001010000 "$d/folder"
	mount | grep ' / \| /System/Volumes/Data ' || true
	for name in older newer yesterday folder; do
		now=$(stat -f %a "$d/$name")
		if [ -d "$d/$name" ]; then ls "$d/$name"; else cat "$d/$name" >/dev/null; fi
		sleep 2
		echo "access time: $name: $now, after a read $(stat -f %a "$d/$name"), it is $(date +%s)"
	done
	now=$(stat -f %a "$d/older")
	cat "$d/older" >/dev/null
	echo "access time: a second read: $now, then $(stat -f %a "$d/older")"
}
access_times

# What becomes of a compressed file whose resource fork somebody sets: ours is decompressed first
# (read-write.md, 7). It judges nothing either.
compressed_forks() {
	local d=$dir/compressed name
	mkdir "$d"
	yes "a line that comes again and again" | head -c 200000 >"$d/plain" || true
	for name in fork header; do ditto --hfsCompression "$d/plain" "$d/$name"; done
	stat -f 'compressed: before: flags %Xf blocks %b' "$d/fork"
	echo "compressed: set the fork: $(xattr -w com.apple.ResourceFork hello "$d/fork" 2>&1 || echo refused)"
	echo "compressed: set the header: $(xattr -w com.apple.decmpfs hello "$d/header" 2>&1 || echo refused)"
	for name in fork header; do
		stat -f "compressed: $name: flags %Xf blocks %b size %z" "$d/$name"
		cmp "$d/plain" "$d/$name" && echo "compressed: $name: the contents are the same"
		echo "compressed: $name: attributes $(xattr "$d/$name" | tr '\n' ' ')"
	done
}
compressed_forks || true

bad=0
seen=0
for packed in "$images"/*.raw.gz; do
	[ -f "$packed" ] || continue
	seen=$((seen + 1))
	image=$dir/$(basename "$packed" .gz)
	gzip -dc "$packed" >"$image"
	judge "$image" || bad=1
	case $image in *-volume-*) files "$image" || bad=1 ;; esac
done
if [ "$seen" -eq 0 ] || [ "$bad" -ne 0 ]; then
	echo "apfswrite: macOS does not agree with $images" >&2
	exit 1
fi
echo "apfswrite: macOS accepts what the kernel wrote ($seen volumes)"
