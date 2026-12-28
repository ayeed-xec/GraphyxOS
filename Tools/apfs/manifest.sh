#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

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

# record_entry <mount> <relative-path>: one JSON entry, no trailing newline.
record_entry() {
	local rel=$2 full=$1/$2 kind target mode ino size uid gid nlink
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

write_entries() {
	local mnt=$1 first=1 p
	printf '[\n'
	while IFS= read -r -d '' p; do
		[ $first -eq 1 ] || printf ',\n'
		first=0
		printf '    '
		record_entry "$mnt" "${p#"$mnt"/}"
	done < <(find "$mnt" -mindepth 1 -print0 | LC_ALL=C sort -z)
	printf '\n  ]'
}
