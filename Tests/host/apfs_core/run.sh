#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libapfs phase 0 core: Fletcher-64, name hash probes, container open
# rejection and, when hdiutil is present, a read of a freshly made APFS image.
# Without an image it exits 77, which forge test counts as skipped.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_core.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)

library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# build <program> <flag>...: a test program with the whole library.
build() {
	local program=$1
	shift
	clang -std=gnu11 "$@" -Wall -Wextra -Werror -Wshadow -Wconversion \
		-I"$library/include" -o "$dir/$program" \
		"${units[@]}" "$root/Tests/host/apfs_core/$program.c"
}

# Programs do not depend on each other, so they are built, and then run, at the same time.
# together <name>... runs the function of each name, prints what they said in order, and fails
# if one of them failed.
together() {
	local name pids=() names=() bad=0 i
	for name in "$@"; do
		"$name" >"$dir/$name.log" 2>&1 &
		pids+=("$!")
		names+=("$name")
	done
	for i in "${!pids[@]}"; do
		if ! wait "${pids[$i]}"; then
			bad=1
			echo "apfs_core: ${names[$i]} failed" >&2
		fi
		cat "$dir/${names[$i]}.log"
	done
	return "$bad"
}

sanitize=(-O1 -g -fsanitize=address -fsanitize=undefined -fno-sanitize-recover=all)
build_check() { build check; }
build_btree() { build btree_write -O2; }
build_spaceman() { build spaceman_model -O2; }
build_checkpoint() { build txn_checkpoint -O2; }
build_writer() { build txn_writer "${sanitize[@]}"; }
build_change() { build volume_change "${sanitize[@]}"; }
build_mkapfs() {
	clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-I"$library/include" -I"$library/src" \
		-o "$dir/mkapfs" "$root/Boot/mkapfs"/*.c \
		"$library/src/fletcher.c" "$library/src/hash.c" "$library/src/unicode_tables.c"
}
together build_check build_btree build_spaceman build_checkpoint build_writer build_change \
	build_mkapfs

# unpack <name>: a fresh copy of the fixtures for one test, which may write to them.
unpack() {
	local gz
	mkdir -p "$dir/$1"
	for gz in "$root"/Tests/fixtures/apfs/*.raw.gz; do
		gzip -dc "$gz" >"$dir/$1/$(basename "$gz" .gz)"
	done
}

# Copy-on-write B-tree updates against an in-memory disk with a random model.
run_btree() { "$dir/btree_write"; }
# Space manager core and free queues against a model, full accounting per checkpoint.
run_spaceman() { "$dir/spaceman_model"; }
# Container transactions and checkpoints. First the pool queue of every checkpoint in every
# fixture, compared with the allocator.
run_checkpoint() {
	unpack checkpoint
	"$dir/txn_checkpoint" --scan "$dir"/checkpoint/*.raw
	"$dir/txn_checkpoint" "$dir/checkpoint/plain.raw" "$dir/checkpoint/roles.raw"
}
# What the writer refuses, takes back and survives: power cuts, and a failure of every read,
# write, barrier and allocation.
run_writer() {
	unpack writer
	"$dir/txn_writer" "$dir/writer/plain.raw" "$dir/writer/roles.raw"
}

# The images that Apple's tools judge below. control-* are untouched, clean-* have empty
# transactions only, and in the others the first volume has really changed: grow adds 600
# extended attributes to a file, shrink takes most of them away again.
judged="$dir/judged"
mkdir -p "$judged"
change() { "$dir/volume_change" "$1" "$judged/$2.raw" "$3"; }
fixture() { gzip -dc "$root/Tests/fixtures/apfs/$1.raw.gz" >"$judged/$2.raw"; }
change_fixture() {
	fixture "$1" "control-$1"
	fixture "$1" "clean-$1"
	fixture "$1" "$1-grown"
	"$dir/txn_checkpoint" --clean "$judged/clean-$1.raw"
	change grow "$1-grown" readme.txt
	cp "$judged/$1-grown.raw" "$judged/$1-shrunk.raw"
	change shrink "$1-shrunk" readme.txt
}
change_plain() { change_fixture plain; }
change_roles() { change_fixture roles; }
# A container that this system's mkapfs made, which any macOS that reads APFS can mount.
source_files="$dir/made-src"
mkdir -p "$source_files/sub"
printf 'hello cab\n' >"$source_files/hello.txt"
change_made() {
	"$dir/mkapfs" -s 64 "$source_files" "$judged/control-made.raw"
	cp "$judged/control-made.raw" "$judged/made-grown.raw"
	change grow made-grown hello.txt
	cp "$judged/made-grown.raw" "$judged/made-shrunk.raw"
	change shrink made-shrunk hello.txt
}
# A container large enough to need CABs: 8 TiB, 65536 chunks, 521 CIBs, 2 CABs. The image only
# stays sparse on a file system that keeps holes (APFS, ext4, xfs), so it is never copied.
number() { od -An -v -tu"$3" -j"$2" -N"$3" "$1" | tr -d ' '; } # number <image> <offset> <bytes>
change_cab() {
	"$dir/mkapfs" -s 8388608 "$source_files" "$judged/cab-8t.raw"
	# The space manager's list of CABs has two entries, and the empty list of the second device
	# starts right after it: fsck_apfs refuses an offset outside the object.
	local space=$((4096 * (1 + $(number "$judged/cab-8t.raw" 104 4))))
	[ "$(number "$judged/cab-8t.raw" $((space + 128)) 4)" -eq \
		$(($(number "$judged/cab-8t.raw" $((space + 80)) 4) + 16)) ]
	"$dir/txn_checkpoint" --write "$judged/cab-8t.raw"
	change grow cab-8t hello.txt
}
shrink_cab() { change shrink cab-8t hello.txt; }

sparse_probe="$dir/sparse-probe"
if command -v truncate >/dev/null 2>&1; then
	truncate -s 10G "$sparse_probe"
else
	mkfile -n 10g "$sparse_probe"
fi
# Allocated KiB: 10485760 means the zeros were written; a hole is near zero.
sparse_kb=$(du -k "$sparse_probe" | {
	read -r kb _
	echo "$kb"
})
: >"$sparse_probe"
tests=(run_btree run_spaceman run_checkpoint run_writer change_plain change_roles change_made)
if [ "$sparse_kb" -lt 10485760 ]; then
	tests+=(change_cab)
else
	echo "apfs_core: SKIP cab checkpoint: filesystem keeps no holes"
fi
together "${tests[@]}"

# judge <image>: Apple's fsck_apfs has nothing to say against it.
judge() {
	local img=$1 tag dev rc keep
	tag=$(basename "$img" .raw)
	if ! hdiutil attach -nomount -readonly -nobrowse \
		-imagekey diskimage-class=CRawDiskImage "$img" >"$dir/$tag.devices" 2>&1; then
		echo "apfs_core: hdiutil could not attach $tag: $(tr '\n' ' ' <"$dir/$tag.devices")"
		return 1
	fi
	read -r dev _ <"$dir/$tag.devices"
	rc=0
	/sbin/fsck_apfs -n "$dev" >"$dir/$tag.fsck" 2>&1 || rc=$?
	hdiutil detach "$dev" >/dev/null 2>&1 || true
	echo "apfs_core: fsck_apfs -n $tag exit $rc"
	while IFS= read -r line; do
		echo "apfs_core: fsck_apfs -n $tag: $line"
	done <"$dir/$tag.fsck"
	# A fixture last mounted by a newer macOS and the default overallocation
	# policy are not rejections; any other warning, error or invalid object is.
	keep=$(grep -vE 'warning: (container has been mounted by APFS version|disabling overallocation repairs by default)' \
		"$dir/$tag.fsck" || true)
	if [ "$rc" -ne 0 ] || grep -qiE 'warning|error|invalid|orphan|could not' <<<"$keep"; then
		echo "apfs_core: fsck_apfs rejected $tag"
		return 1
	fi
}

# mounted <image> <function> <argument>...: runs the function with the mount point of the first
# volume first. Every volume gets a directory of its own: with one -mountpoint for a container of
# several volumes any of them can be the one that shows. Returns 2 when macOS mounts none.
mounted() {
	local img=$1 check=$2 tag at line dev mnt="" disk="" rc=0
	shift 2
	tag=$(basename "$img" .raw)
	at=$(mktemp -d "$dir/$tag.mnt.XXXXXX")
	if ! hdiutil attach -readonly -nobrowse -mountrandom "$at" \
		-imagekey diskimage-class=CRawDiskImage "$img" >"$dir/$tag.mount" 2>&1; then
		echo "apfs_core: mount $tag: $(tr '\n' ' ' <"$dir/$tag.mount")"
		return 2
	fi
	# A line has a device, its type and, after the last tab, where it is mounted.
	while IFS= read -r line; do
		read -r dev _ <<<"$line"
		[ -n "$disk" ] || disk=$dev
		case "$dev:${line##*$'\t'}" in
		/dev/disk*s1:/*) [ -n "$mnt" ] || mnt=${line##*$'\t'} ;;
		esac
	done <"$dir/$tag.mount"
	if [ -z "$mnt" ]; then
		echo "apfs_core: mount $tag: the first volume is not mounted"
		rc=1
	else
		"$check" "$mnt" "$@" || rc=1
	fi
	if [ "$rc" -ne 0 ]; then
		tr '\t' ' ' <"$dir/$tag.mount"
		if [ -n "$mnt" ]; then ls -la "$mnt"; fi
	fi
	hdiutil detach "$disk" >/dev/null 2>&1 || true
	echo "apfs_core: mount $tag: attached, contents exit $rc"
	return "$rc"
}

# has_files <mount point> <file> <attributes>: the file's text, and what volume_change left.
has_files() {
	local file="$1/$2" sum want got
	case "$2" in
	hello.txt) want=$(shasum -a 256 "$source_files/hello.txt") ;;
	*) want="9d200b2d74126958ddf9cd6b7d955a8bfb324b3228bdaebfb8d24baa10bd261e" ;;
	esac
	sum=$(shasum -a 256 "$file")
	if [ "${sum%% *}" != "${want%% *}" ]; then
		echo "apfs_core: $file has other contents"
		return 1
	fi
	got=$(xattr "$file" | grep -c '^org\.example\.' || true)
	if [ "$got" -ne "$3" ]; then
		echo "apfs_core: $file has $got attributes, not $3"
		return 1
	fi
	# The value of attribute 10 has 371 bytes, the first of them 70.
	[ "$3" -eq 0 ] || [ "$(xattr -px org.example.010.abcdefghi "$file" | tr -d ' \n' |
		tr '[:upper:]' '[:lower:]' | cut -c 1-6)" = 464748 ]
}

# mount_check <kind> <file>: the changed images mount if the untouched one does.
mount_check() {
	local kind=$1 file=$2 rc=0
	mounted "$judged/control-$kind.raw" has_files "$file" 0 || rc=$?
	if [ "$rc" -eq 2 ]; then
		echo "apfs_core: SKIP mount of $kind: this macOS does not mount the untouched image either"
		return 0
	fi
	[ "$rc" -eq 0 ] || return 1
	mounted "$judged/$kind-grown.raw" has_files "$file" 600 || rc=1
	mounted "$judged/$kind-shrunk.raw" has_files "$file" 60 || rc=1
	return "$rc"
}

# Apple's own tools judge the images the writer changed, on macOS only.
if [ "$(uname -s)" = Darwin ] && [ -x /sbin/fsck_apfs ]; then
	bad=0
	sw_vers
	for img in "$judged"/*.raw; do
		judge "$img" || bad=1
	done
	mount_check plain readme.txt || bad=1
	mount_check roles readme.txt || bad=1
	mounted "$judged/control-made.raw" has_files hello.txt 0 || bad=1
	mount_check made hello.txt || bad=1
	if [ -f "$judged/cab-8t.raw" ]; then
		mounted "$judged/cab-8t.raw" has_files hello.txt 600 || bad=1
		shrink_cab || bad=1
		judge "$judged/cab-8t.raw" || bad=1
		mounted "$judged/cab-8t.raw" has_files hello.txt 60 || bad=1
	fi
	if [ "$bad" -ne 0 ]; then
		echo "apfs_core: Apple's tools rejected an image" >&2
		exit 1
	fi
elif [ -f "$judged/cab-8t.raw" ]; then
	shrink_cab
fi

image=""
if command -v hdiutil >/dev/null 2>&1; then
	src="$dir/src"
	mkdir -p "$src/sub"
	printf 'hello apfs core\n' >"$src/hello.txt"
	printf 'nested\n' >"$src/sub/nested.txt"
	if hdiutil create -quiet -volname apfstest -srcfolder "$src" -fs APFS -layout NONE -ov \
		-size 16m -format UDRW -o "$dir/apfs_test.dmg" >/dev/null 2>&1; then
		if [ -f "$dir/apfs_test.dmg" ]; then
			image="$dir/apfs_test.dmg"
		fi
	fi
fi

if [ -n "$image" ]; then
	"$dir/check" "$image"
	echo "apfs_core: all checks passed"
else
	# The core checks still run, so a failure there fails the test; the image
	# read did not, so the test is a skip (exit 77), never a pass.
	"$dir/check"
	echo "apfs_core: PARTIAL SKIP image: hdiutil could not create an APFS image here"
	exit 77
fi
