#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build the APFS parity corpus (Docs/design/apfs/test-plan.md, "Corpus"):
# raw UDIF-free APFS images made with hdiutil and diskutil only, each with a
# <image>.manifest.json describing what a reader must find in it.
#
# Owner-run on a Mac (raw /dev access is needed). It never touches an existing
# file: it refuses to run when an output already exists. Run it as
#
#     Tools/apfs/make-corpus.sh -o .scratch/apfs-corpus/<run> [case ...]
#
# and check the .raw.gz and .raw.manifest.json pairs into Tests/fixtures/apfs/.
#
# Flags marked UNVERIFIED were not confirmed from a manual page on the Mac
# that runs this script. These were checked against `man hdiutil` and
# `man diskutil` here (macOS 26.3): hdiutil create -fs APFS -layout NONE,
# attach of a .cdr-named raw image (the imagekey is not honoured), convert -format UDTO (writes
# a raw .cdr), diskutil apfs addVolume <container> APFS <name> -role D
# -nomount. Still to confirm on 26.5: the -fs spelling "Case-sensitive APFS",
# ditto --hfsCompression, mkfile -n leaving a sparse extent on APFS, and
# which /dev entry of `hdiutil attach` output is the container.

set -euo pipefail

usage() {
	echo "usage: $0 -o <outdir> [case ...]" >&2
	echo "cases: $every" >&2
	echo "encrypted and snapshots are not made by this script yet" >&2
	exit 2
}

every="plain casesens normalization xattrs hardlinks clones sparse compressed roles full aged"

outdir=
cases=()
while [ $# -gt 0 ]; do
	case $1 in
	-o)
		[ $# -ge 2 ] || usage
		outdir=$2
		shift 2
		;;
	-*)
		usage
		;;
	*)
		cases+=("$1")
		shift
		;;
	esac
done
[ -n "$outdir" ] || usage

if [ "$(uname -s)" != "Darwin" ]; then
	echo "make-corpus: this script runs on a Mac (it needs hdiutil and diskutil)" >&2
	exit 1
fi

if [ ${#cases[@]} -eq 0 ]; then
	for c in $every; do cases+=("$c"); done
fi
for c in "${cases[@]}"; do
	case " $every " in
	*" $c "*) ;;
	*)
		echo "make-corpus: unknown or unsupported case '$c'" >&2
		echo "encrypted and snapshots are not made by this script yet" >&2
		exit 2
		;;
	esac
done

# Never overwrite: every output name must be free before anything runs.
for c in "${cases[@]}"; do
	for f in "$outdir/$c.raw" "$outdir/$c.raw.gz" \
		"$outdir/$c.raw.manifest.json" "$outdir/$c.fsck.txt"; do
		if [ -e "$f" ]; then
			echo "make-corpus: $f exists; pick a fresh -o directory" >&2
			exit 1
		fi
	done
done
mkdir -p "$outdir" || exit 1

work=$(mktemp -d "$outdir/.tmp-make-corpus.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT

product_version=$(sw_vers -productVersion)
build_version=$(sw_vers -buildVersion)
arch=$(uname -m)

# json_str <string>: a JSON string literal. Corpus names are ASCII or UTF-8
# written by this script, so only backslash and quote can need escaping.
json_str() {
	local s=$1
	s=${s//\\/\\\\}
	s=${s//\"/\\\"}
	printf '"%s"' "$s"
}

sha256_file() {
	local h _
	set -- $(shasum -a 256 "$1")
	h=$1
	printf '%s' "$h"
}

first_field() {
	local s=$1
	s=${s%%[[:space:]]*}
	printf '%s' "$s"
}

# record_entry <mount> <relative-path>: one JSON entry, no trailing newline.
record_entry() {
	local mnt=$1 rel=$2 full=$mnt/$rel kind target mode ino size uid gid nlink
	local flags birth mtime ctime hash xs name first
	kind=file
	if [ -L "$full" ]; then
		kind=symlink
	elif [ -d "$full" ]; then
		kind=dir
	fi
	printf '{"path": %s, "type": "%s"' "$(json_str "$rel")" "$kind"
	if [ "$kind" = symlink ]; then
		target=$(readlink "$full")
		printf ', "target": %s' "$(json_str "$target")"
	else
		mode=$(stat -f '%Lp' "$full")
		ino=$(stat -f '%i' "$full")
		size=$(stat -f '%z' "$full")
		uid=$(stat -f '%u' "$full")
		gid=$(stat -f '%g' "$full")
		nlink=$(stat -f '%l' "$full")
		flags=$(stat -f '%f' "$full")
		birth=$(stat -f '%FB' "$full")
		mtime=$(stat -f '%Fm' "$full")
		ctime=$(stat -f '%Fc' "$full")
		# %Lp prints the permission bits as octal; the manifest holds them in
		# decimal so a JSON reader compares them to st_mode & 07777 directly.
		mode=$((8#$mode))
		printf ', "mode": %s, "inode": %s, "size": %s' "$mode" "$ino" "$size"
		printf ', "uid": %s, "gid": %s, "nlink": %s, "flags": %s' \
			"$uid" "$gid" "$nlink" "$flags"
		printf ', "birth_ns": %s, "mtime_ns": %s, "ctime_ns": %s' \
			"$birth" "$mtime" "$ctime"
		if [ "$kind" = file ]; then
			hash=$(sha256_file "$full")
			printf ', "sha256": %s' "$(json_str "$hash")"
		fi
	fi
	xs=$(xattr "$full" 2>/dev/null || :)
	if [ -n "$xs" ]; then
		printf ', "xattrs": ['
		first=1
		while IFS= read -r name; do
			[ -n "$name" ] || continue
			[ $first -eq 1 ] || printf ', '
			first=0
			printf '%s' "$(json_str "$name")"
		done <<EOF
$xs
EOF
		printf ']'
	fi
	printf '}'
}

# write_manifest <case> <image-name> <mount> <volume-name> <case-insensitive 0|1>
write_manifest() {
	local c=$1 image=$2 mnt=$3 volname=$4 ci=$5
	local raw="$outdir/$image" list="$work/$c.paths" out="$outdir/$image.manifest.json"
	local rel first
	: >"$list"
	# -mindepth 1 skips the mount root; sort -z keeps parents before children
	# and is safe for any byte in a name.
	find "$mnt" -mindepth 1 -print0 | sort -z |
		while IFS= read -r -d '' p; do
			rel=${p#"$mnt"/}
			printf '%s\0' "$rel" >>"$list"
		done
	{
		printf '{\n  "schema": "apfs-corpus-manifest/1",\n'
		printf '  "case": %s,\n' "$(json_str "$c")"
		printf '  "image": %s,\n' "$(json_str "$image")"
		printf '  "image_size": %s,\n' "$(stat -f '%z' "$raw")"
		printf '  "image_sha256": %s,\n' "$(json_str "$(sha256_file "$raw")")"
		printf '  "volume_index": 0,\n'
		printf '  "volume": {"name": %s, "case_insensitive": %s},\n' \
			"$(json_str "$volname")" "$ci"
		printf '  "made_on": {"product_version": %s, "build_version": %s, "arch": %s},\n' \
			"$(json_str "$product_version")" "$(json_str "$build_version")" \
			"$(json_str "$arch")"
		printf '  "entries": [\n'
		first=1
		while IFS= read -r -d '' rel; do
			[ $first -eq 1 ] || printf ',\n'
			first=0
			printf '    '
			record_entry "$mnt" "$rel"
		done <"$list"
		printf '\n  ]\n}\n'
	} >"$out"
}

# case_insensitive_probe <mount>: 1 when the volume folds case, read from
# behavior: create CaseProbeFile, look it up as caseprobefile. The file stays
# and is part of the manifest.
case_insensitive_probe() {
	local mnt=$1
	: >"$mnt/CaseProbeFile"
	if [ -e "$mnt/caseprobefile" ]; then
		printf '1'
	else
		printf '0'
	fi
}

# make_image <case> <volume-name> <size-mb> [fs]: an empty APFS image,
# converted to a raw UDTO file. -layout NONE gives no partition map.
make_image() {
	local c=$1 volname=$2 size=$3 fs=${4:-APFS} tmp="$work/$c.dmg"
	hdiutil create -quiet -ov -volname "$volname" -fs "$fs" -size "${size}m" \
		-layout NONE -o "$tmp"
	hdiutil convert "$tmp" -format UDTO -o "$work/$c" >/dev/null
	mv "$work/$c.cdr" "$outdir/$c.raw"
	printf '%s.raw\n' "$c"
}

attach_raw() {
	local link=$work/$1.cdr
	[ -e "$link" ] || ln "$outdir/$1" "$link"
	shift
	hdiutil attach -noverify "$@" "$link"
}

fill_pattern() {
	local out=$1 count=$2 i=0
	: >"$out"
	while [ $i -lt "$count" ]; do
		printf 'x%06d\n' "$i" >>"$out"
		i=$((i + 1))
	done
}

plain_populate() {
	local mnt=$1 i
	mkdir "$mnt/docs" "$mnt/empty dir"
	: >"$mnt/empty.txt"
	printf 'hello apfs\n' >"$mnt/readme.txt"
	printf 'with space\n' >"$mnt/with space.txt"
	i=1
	while [ $i -le 4 ]; do
		printf 'block %s\n' "$i" >"$mnt/docs/f$i.txt"
		i=$((i + 1))
	done
	fill_pattern "$mnt/big.txt" 16384
}

casesens_populate() {
	local mnt=$1
	# On a case-sensitive volume both names exist; on an insensitive one the
	# second creat reopens the first and the manifest records one file.
	printf 'upper\n' >"$mnt/Name.txt"
	printf 'lower\n' >"$mnt/name.txt"
}

normalization_populate() {
	local mnt=$1
	# NFC uses U+00E9 (c3 a9); an NFD spelling is e + U+0301 (65 cc 81). The
	# volume folds one onto the other, so the manifest records the stored form.
	printf 'nfc\n' >"$mnt/café.txt"
	printf 'composed\n' >"$mnt/ÄÖÜ.txt"
	printf 'ascii\n' >"$mnt/ascii.txt"
	printf 'nfd path\n' >"$mnt/cafe$(printf '\xcc\x81')-nfd.txt"
}

xattrs_populate() {
	local mnt=$1 big i
	: >"$mnt/f"
	xattr -w org.graphyx.test.small "tiny value" "$mnt/f"
	big=""
	i=0
	while [ $i -lt 1000 ]; do
		big="$big 0123456789abcdef"
		i=$((i + 1))
	done
	# A value this large is stored stream-backed (out of line), not inline.
	xattr -w org.graphyx.test.big "$big" "$mnt/f"
	xattr -w com.apple.probe.manifest "finder info stand-in" "$mnt/f"
	: >"$mnt/no-xattrs.txt"
}

hardlinks_populate() {
	local mnt=$1
	printf 'shared content\n' >"$mnt/first.txt"
	ln "$mnt/first.txt" "$mnt/second.txt"
	mkdir "$mnt/sub"
	ln "$mnt/first.txt" "$mnt/sub/third.txt"
}

clones_populate() {
	local mnt=$1
	fill_pattern "$mnt/clone-src.bin" 32768
	# cp -c clones: both names share extents until one is written.
	cp -c "$mnt/clone-src.bin" "$mnt/clone-a.bin"
	cp -c "$mnt/clone-src.bin" "$mnt/clone-b.bin"
	# Rewriting the first bytes of one clone forks its extents.
	printf 'CHANGED' | dd of="$mnt/clone-a.bin" bs=1 seek=0 conv=notrunc 2>/dev/null
}

sparse_populate() {
	local mnt=$1
	# UNVERIFIED: mkfile -n creates a sparse file on HFS+; on APFS the hole
	# must remain a sparse extent. The manifest size and the image size agree
	# either way, so read the extents (phase 2+) to tell them apart.
	mkfile -n 4194304 "$mnt/sparse.bin"
	printf 'tail\n' | dd of="$mnt/sparse.bin" bs=1 seek=4194296 conv=notrunc \
		2>/dev/null
}

compressed_populate() {
	local mnt=$1
	printf 'compress me compress me compress me\n' >"$mnt/small.txt"
	fill_pattern "$mnt/large.txt" 32768
	fill_pattern "$mnt/edge.txt" 8192
	fill_pattern "$mnt/mixed.bin" 20000
	dd if=/dev/urandom bs=1024 count=96 2>/dev/null >>"$mnt/mixed.bin"
	mkdir "$mnt/compressed"
	ditto --hfsCompression "$mnt/edge.txt" "$mnt/compressed/edge.txt"
	ditto --hfsCompression "$mnt/mixed.bin" "$mnt/compressed/mixed.bin"
	# UNVERIFIED: --hfsCompression asks ditto to store files with decmpfs
	# compression; the algorithms macOS picks for APFS are observed only.
	ditto --hfsCompression "$mnt/small.txt" "$mnt/compressed/small.txt"
	ditto --hfsCompression "$mnt/large.txt" "$mnt/compressed/large.txt"
}

# plist_get <key path>: one value from a plist on stdin, or nothing.
plist_get() {
	plutil -extract "$1" raw -o - - 2>/dev/null || :
}

# image_container <mount> <attach output>: the APFS container of the volume
# mounted at <mount>, printed as diskN, only if it is safe to add a volume to:
# its physical store must be a device this image's hdiutil attach created, and
# it must not be the container of /. Anything else is an error, so addVolume
# can never touch a disk the script did not attach.
# UNVERIFIED on 26.5: the diskutil info -plist keys APFSContainerReference
# and APFSPhysicalStores.<n>.APFSPhysicalStore.
image_container() {
	local mnt=$1 attach_out=$2 container store root_container first found
	container=$(diskutil info -plist "$mnt" | plist_get APFSContainerReference)
	store=$(diskutil info -plist "$container" |
		plist_get APFSPhysicalStores.0.APFSPhysicalStore)
	root_container=$(diskutil info -plist / | plist_get APFSContainerReference)
	case $container in
	disk[0-9]*) ;;
	*)
		echo "make-corpus: no APFS container for $mnt" >&2
		return 1
		;;
	esac
	if [ "$container" = "$root_container" ]; then
		echo "make-corpus: $mnt resolves to the boot container $container; refusing" >&2
		return 1
	fi
	case $store in
	disk[0-9]*) ;;
	*)
		echo "make-corpus: no physical store for $container" >&2
		return 1
		;;
	esac
	found=0
	while read -r first _; do
		if [ "$first" = "/dev/$store" ]; then
			found=1
		fi
	done <<EOF
$attach_out
EOF
	if [ "$found" -ne 1 ]; then
		echo "make-corpus: $container is stored on $store, which this image's attach did not create; refusing" >&2
		return 1
	fi
	printf '%s\n' "$container"
}

roles_populate() {
	local mnt=$1 attach_out=$2 container
	container=$(image_container "$mnt" "$attach_out") || exit 1
	diskutil apfs addVolume "$container" APFS graphyx-data -role D -nomount
	plain_populate "$mnt"
}

full_populate() {
	local mnt=$1 status=0
	: >"$mnt/keep-1.txt"
	printf 'k2\n' >"$mnt/keep-2.txt"
	# Fill until ENOSPC: dd fails, which is the point. The partial filler is
	# removed, then the freed space is used again.
	dd if=/dev/zero of="$mnt/filler.bin" bs=1048576 || status=$?
	if [ "$status" -eq 0 ]; then
		echo "make-corpus: full case: filler.bin did not hit ENOSPC, pick a smaller image" >&2
		exit 1
	fi
	rm "$mnt/filler.bin"
	printf 'after-full\n' >"$mnt/after-full.txt"
}

aged_populate() {
	local mnt=$1 i=1
	plain_populate "$mnt"
	while [ $i -le 5 ]; do
		printf 'gen %s\n' "$i" >"$mnt/generation.txt"
		printf 'churn %s\n' "$i" >"$mnt/docs/churn$i.txt"
		rm "$mnt/docs/churn$i.txt"
		i=$((i + 1))
	done
}

# run_case <case>: image, populate, detach, fsck, read-only walk, gzip.
run_case() {
	local c=$1 volname="apfs-$c" size fs=APFS image mount dev out ci status
	case $c in
	plain) size=64 ;;
	roles) size=576 ;;
	full) size=32 ;;
	aged) size=64 ;;
	*) size=32 ;;
	esac
	case $c in
	casesens)
		# UNVERIFIED: the exact -fs spelling of the case-sensitive variant.
		fs="Case-sensitive APFS"
		;;
	esac
	image=$(make_image "$c" "$volname" "$size" "$fs")

	mount="$work/mnt-$c"
	mkdir -p "$mount"
	# First mount, read-write: populate, then detach so writes reach the image.
	out=$(attach_raw "$image" -readwrite -mountpoint "$mount")
	case $c in
	roles) roles_populate "$mount" "$out" ;;
	*) "${c}_populate" "$mount" ;;
	esac
	ci=$(case_insensitive_probe "$mount")
	sync
	hdiutil detach "$mount" >/dev/null

	# Second mount, read-only: fsck on the unmounted device, then the walk.
	dev=$(first_field "$(attach_raw "$image" -readonly -nomount)")
	{
		status=0
		/sbin/fsck_apfs -n "$dev" 2>&1 || status=$?
		printf 'fsck_apfs exit %s\n' "$status"
	} >"$outdir/$c.fsck.txt"
	attach_raw "$image" -readonly -mountpoint "$mount" >/dev/null
	write_manifest "$c" "$image" "$mount" "$volname" "$ci"
	hdiutil detach "$mount" >/dev/null

	# Gzip copy for check-in: the raw image is mostly zeros.
	gzip -9 -c "$outdir/$image" >"$outdir/$image.gz"
	printf 'make-corpus: %s: %s (%s bytes raw)\n' "$c" "$image" \
		"$(stat -f '%z' "$outdir/$image")"
}

for c in "${cases[@]}"; do
	run_case "$c"
done

printf 'make-corpus: done: %s images in %s\n' "${#cases[@]}" "$outdir"
