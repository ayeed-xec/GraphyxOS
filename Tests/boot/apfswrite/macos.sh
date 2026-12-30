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
