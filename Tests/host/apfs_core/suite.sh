# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What the APFS suites that write images share. The script that reads this has set suite (its
# name), root (the repository) and dir (its build directory).
# shellcheck disable=SC2154

library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# compile <program> <flag or source>...: a program with the whole library.
compile() {
	local program=$1
	shift
	clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-I"$library/include" -o "$dir/$program" "${units[@]}" "$@"
}

# For the scripts that build with the sanitizers.
# shellcheck disable=SC2034
sanitize=(-O1 -g -fsanitize=address -fsanitize=undefined -fno-sanitize-recover=all)

build_mkapfs() {
	clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-I"$library/include" -I"$library/src" \
		-o "$dir/mkapfs" "$root/Boot/mkapfs"/*.c \
		"$library/src/fletcher.c" "$library/src/hash.c" "$library/src/unicode_tables.c"
}

# Programs do not depend on each other, so they are built, and then run, at the same time.
# together <name>... runs the function of each name, prints what they said in order, and fails
# if one of them failed.
together() {
	local name pids=() names=() logs=() bad=0 i
	for name in "$@"; do
		logs+=("$(mktemp "$dir/$name.log.XXXXXX")")
		"$name" >"${logs[${#logs[@]} - 1]}" 2>&1 &
		pids+=("$!")
		names+=("$name")
	done
	for i in "${!pids[@]}"; do
		if ! wait "${pids[$i]}"; then
			bad=1
			echo "$suite: ${names[$i]} failed" >&2
		fi
		cat "${logs[$i]}"
	done
	return "$bad"
}

# judge <image> [torn]: Apple's fsck_apfs has nothing to say against it. When a power cut tore a
# superblock or a map of the checkpoint that did not come about, it may name that object and pass
# over its checkpoint, but nothing else.
judge() {
	local img=$1 torn=${2:-} tag dev rc keep known
	tag=$(basename "$img" .raw)
	if ! hdiutil attach -nomount -readonly -nobrowse \
		-imagekey diskimage-class=CRawDiskImage "$img" >"$dir/$tag.devices" 2>&1; then
		echo "$suite: hdiutil could not attach $tag: $(tr '\n' ' ' <"$dir/$tag.devices")"
		return 1
	fi
	read -r dev _ <"$dir/$tag.devices"
	rc=0
	/sbin/fsck_apfs -n "$dev" >"$dir/$tag.fsck" 2>&1 || rc=$?
	hdiutil detach "$dev" >/dev/null 2>&1 || true
	echo "$suite: fsck_apfs -n $tag exit $rc"
	while IFS= read -r line; do
		echo "$suite: fsck_apfs -n $tag: $line"
	done <"$dir/$tag.fsck"
	# A fixture last mounted by a newer macOS and the default overallocation
	# policy are not rejections; any other warning, error or invalid object is.
	known='warning: (container has been mounted by APFS version|disabling overallocation repairs by default)'
	if [ "$torn" = torn ]; then
		known="$known|error: object \\(oid 0x[0-9a-f]+\\): o_[a-z]+ |warning: checkpoint [0-9]+ fsck_obj_phys failed"
	fi
	keep=$(grep -vE "$known" "$dir/$tag.fsck" || true)
	if [ "$rc" -ne 0 ] || ! grep -q 'The container .* appears to be OK' "$dir/$tag.fsck" || grep -qiE 'warning|error|invalid|orphan|could not' <<<"$keep"; then
		echo "$suite: fsck_apfs rejected $tag"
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
		echo "$suite: mount $tag: $(tr '\n' ' ' <"$dir/$tag.mount")"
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
		echo "$suite: mount $tag: the first volume is not mounted"
		rc=1
	else
		"$check" "$mnt" "$@" || rc=1
	fi
	if [ "$rc" -ne 0 ]; then
		tr '\t' ' ' <"$dir/$tag.mount"
		if [ -n "$mnt" ]; then ls -la "$mnt"; fi
	fi
	hdiutil detach "$disk" >/dev/null 2>&1 || true
	echo "$suite: mount $tag: attached, contents exit $rc"
	return "$rc"
}
