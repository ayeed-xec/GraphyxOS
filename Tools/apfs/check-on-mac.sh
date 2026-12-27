#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/manifest.sh"

usage() {
	echo "usage: $0 -o <new directory> <image> [manifest]" >&2
	echo "the manifest is <image>.manifest.json unless it is given" >&2
	exit 2
}

[ $# -ge 3 ] && [ $# -le 4 ] && [ "$1" = -o ] && [ -n "$2" ] || usage
out=$2
image=$3
manifest=${4:-$image.manifest.json}
if [ "$(uname -s)" != Darwin ]; then
	echo "check-on-mac: this script runs on a Mac" >&2
	exit 2
fi
for f in "$image" "$manifest"; do
	[ -f "$f" ] || {
		echo "check-on-mac: no file $f" >&2
		exit 2
	}
done
[ ! -e "$out" ] || {
	echo "check-on-mac: $out exists; every run gets a new directory" >&2
	exit 2
}
mkdir -p "$out"
out=$(cd "$out" && pwd -P)
copy=$out/image.raw
root=$out/volumes
mkdir "$root"
mount=
disk=
step="copying the image"

release() {
	local tries=0
	[ -n "$disk" ] || return 0
	until hdiutil detach "$disk" >>"$out/log" 2>&1; do
		tries=$((tries + 1))
		[ "$tries" -lt 5 ] || return 1
		sleep 1
	done
	disk=
}

finish() {
	local status=$? word=FAIL reason=": $step"
	trap - EXIT
	if ! release; then
		hdiutil detach "$disk" -force >>"$out/log" 2>&1 ||
			echo "check-on-mac: $disk is still attached" >&2
		status=1
	fi
	if [ "$status" -eq 0 ]; then
		word=PASS
		reason=
	else
		status=1
	fi
	echo "$word $(basename "$image") on macOS $(sw_vers -productVersion) ($(sw_vers -buildVersion))$reason"
	exit "$status"
}
trap finish EXIT

attach() {
	hdiutil attach -imagekey diskimage-class=CRawDiskImage -nobrowse "$@" "$copy" >"$out/devices" 2>>"$out/log"
	read -r disk _ <"$out/devices"
	case $disk in
	/dev/disk[0-9]*) ;;
	*)
		disk=
		return 1
		;;
	esac
}

attach_volume() {
	local container='' device type _
	attach "$@" -mountroot "$root"
	while read -r device type _; do
		case $type in
		41504653-0000-11AA-AA11-*) container=${device%s*} ;;
		esac
	done <"$out/devices"
	[ -n "$container" ] || return 1
	mount=$(diskutil info -plist "${container}s$((index + 1))" | plutil -extract MountPoint raw -o - -)
	[ -d "$mount" ]
}

fsck() {
	local status=0
	attach -readonly -nomount
	/sbin/fsck_apfs -n "$disk" >"$out/$1" 2>&1 || status=$?
	release
	if [ "$status" -ne 0 ] || grep -iE 'warning|error|invalid' "$out/$1" >&2; then
		echo "check-on-mac: fsck_apfs exit $status, see $out/$1" >&2
		return 1
	fi
}

change() {
	local dir=$mount/graphyx-check file
	mkdir "$dir"
	while IFS= read -r -d '' file; do
		cp -c "$file" "$dir/clone"
		printf 'changed\n' >>"$dir/clone"
		printf 'changed\n' >>"$file"
		mv "$file" "$dir/moved"
		break
	done < <(find "$mount" -name .fseventsd -prune -o -type f -size +0 -print0)
	dd if=/dev/zero of="$dir/large" bs=65536 count=32 2>>"$out/log"
	printf 'middle' | dd of="$dir/large" bs=1 seek=100000 conv=notrunc 2>>"$out/log"
	ln "$dir/large" "$dir/link"
	ln -s large "$dir/symlink"
	xattr -w org.graphyx.check value "$dir/large"
	for file in 1 2 3 4 5 6 7 8; do
		echo "$file" >"$dir/$file"
	done
	rm "$dir/2" "$dir/4" "$dir/6"
	mv "$dir/1" "$dir/8"
}

listing() {
	write_entries "$mount" >"$out/$1" 2>>"$out/errors"
	[ ! -s "$out/errors" ] || {
		cat "$out/errors" >&2
		return 1
	}
}

same() {
	diff "$out/$1" "$out/$2" >"$out/$3" || {
		head -20 "$out/$3" >&2
		return 1
	}
}

cp "$image" "$copy"
chmod u+w "$copy"
step="reading the manifest"
[ "$(plutil -extract schema raw -o - "$manifest")" = apfs-corpus-manifest/1 ]
[ "$(plutil -extract image_sha256 raw -o - "$manifest")" = "$(sha256_file "$copy")" ]
index=$(plutil -extract volume_index raw -o - "$manifest")
name=$(plutil -extract volume.name raw -o - "$manifest")
plutil -extract entries xml1 -o "$out/wanted" "$manifest"
step="the first fsck_apfs -n"
fsck fsck-before
step="mounting for reading"
attach_volume -readonly -owners on
step="comparing with the manifest"
[ "$(diskutil info -plist "$mount" | plutil -extract VolumeName raw -o - -)" = "$name" ]
listing found.json
{
	printf '{"entries": '
	cat "$out/found.json"
	printf '}'
} >"$out/found.wrapped"
plutil -extract entries xml1 -o "$out/found" "$out/found.wrapped"
same wanted found differences
step="detaching"
release
step="mounting for writing"
attach_volume -readwrite -owners off
step="changing the volume"
change
sync
step="listing the changed volume"
listing changed.json
step="detaching after the changes"
release
step="the second fsck_apfs -n"
fsck fsck-after
step="mounting again"
attach_volume -readonly -owners off
step="reading back the changes"
listing again.json
for f in changed again; do
	grep -v '"path": ".fseventsd' "$out/$f.json" >"$out/$f"
done
same changed again changes-lost
step="the last detach"
release
