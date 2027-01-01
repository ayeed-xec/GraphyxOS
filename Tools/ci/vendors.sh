#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The one shell reader of VENDORS. It is sourced, never run:
#
#   . "$root/Tools/ci/vendors.sh"
#   vendors_read "$root/VENDORS"
#
# VENDORS is TOML, and forge parses it as such. This reader accepts only the
# subset the file uses: comments, blank lines, [[vendor]] headers and one-line
# `key = value` pairs with a known key. Anything else, a key set twice and an
# entry without a name, path or licence are errors that exit 1, so a line forge
# reads one way cannot be skipped here.
#
# After vendors_read, entry i is vendor_names[i], vendor_paths[i],
# vendor_upstreams[i], vendor_tags[i], vendor_commits[i], vendor_trees[i],
# vendor_lics[i], vendor_fetches[i] (true or empty) and vendor_prunes[i] (one
# path per line); vendors_index_of <name> finds its i in vendors_i.
# vendor_pathspecs prints the `:!` git pathspecs that exclude every vendored
# tree, so a gate skips VENDORS-pinned paths without naming any of them.

vendors_die() {
	echo "error: $*" >&2
	exit 1
}

# validate_rel <path> <what>: a VENDORS path is untrusted input. It must stay
# inside the repository, name no dot or empty component, and fit the bounds a
# path needs to be usable.
validate_rel() {
	local p=$1 what=$2
	[ -n "$p" ] || vendors_die "$what is empty"
	[ "${#p}" -le 4096 ] || vendors_die "$what is longer than 4096 bytes"
	case $p in
	/*) vendors_die "$what '$p' is absolute" ;;
	*/) vendors_die "$what '$p' ends with a slash" ;;
	esac
	[[ $p == *[[:cntrl:]]* ]] && vendors_die "$what contains a control character"
	case "/$p/" in
	*//* | */./* | */../*) vendors_die "$what '$p' has an empty or dot component" ;;
	esac
	return 0
}

vendor_names=()
vendor_paths=()
vendor_upstreams=()
vendor_tags=()
vendor_commits=()
vendor_trees=()
vendor_lics=()
vendor_fetches=()
vendor_prunes=()

# vendors_index_of <name>: the i whose vendor_names[i] is <name>, in
# vendors_i. A scan, because bash 3.2 — which macOS still ships as /bin/bash —
# has no associative arrays, and the gate scripts must run where a developer
# builds. VENDORS holds a handful of entries, so the scan is free.
vendors_i=''
vendors_index_of() {
	local i
	[ "${#vendor_names[@]}" -gt 0 ] || return 1
	for i in "${!vendor_names[@]}"; do
		[ "${vendor_names[i]}" != "$1" ] || {
			# shellcheck disable=SC2034 # read by every gate that sources this file
			vendors_i=$i
			return 0
		}
	done
	return 1
}

# vendor_pathspecs: print the git pathspecs that exclude every vendored tree
# VENDORS pins, one per line, for `git ls-files` and friends. Call vendors_read
# first: it dies on a VENDORS it cannot read, and an empty list of vendored
# trees is an error too, so a gate can never silently scan nothing. Both the
# directory itself and everything under it are named, so the exclusion holds
# for callers that use plain pathspecs and for `:(glob)` callers.
vendor_pathspecs() {
	local i
	[ "${#vendor_paths[@]}" -gt 0 ] || vendors_die "VENDORS lists no vendored trees"
	for i in "${!vendor_paths[@]}"; do
		printf ':!%s\n' "${vendor_paths[i]}"
		printf ':!%s/**\n' "${vendor_paths[i]}"
	done
}

# vendors_finish: record the entry vendors_read has just read; it sees
# vendors_read's locals.
vendors_finish() {
	local existing
	[ "$in_entry" -eq 1 ] || return 0
	[ -n "$name" ] || vendors_die "$file:$lineno: a vendor entry has no name"
	[ -n "$path" ] || vendors_die "$file:$lineno: vendor $name has no path"
	[ -n "$lic" ] || vendors_die "$file:$lineno: vendor $name has no license"
	[[ $name =~ ^[A-Za-z0-9._-]+$ ]] ||
		vendors_die "$file:$lineno: vendor name '$name' is not a plain name"
	[ "${#vendor_names[@]}" -gt 0 ] || existing=''
	for existing in ${vendor_names[@]+"${vendor_names[@]}"}; do
		[ "$existing" != "$name" ] ||
			vendors_die "$file:$lineno: two entries are named $name"
	done
	validate_rel "$path" "$file:$lineno: path"
	vendor_names+=("$name")
	vendor_paths+=("$path")
	vendor_upstreams+=("$upstream")
	vendor_tags+=("$tag")
	vendor_commits+=("$commit")
	vendor_trees+=("$tree")
	vendor_lics+=("$lic")
	vendor_fetches+=("$fetch")
	vendor_prunes+=("$prunes")
}

vendors_read() {
	local file=$1 line key raw value list item in_entry=0 lineno=0 seen=''
	local name='' path='' upstream='' tag='' commit='' tree='' lic='' fetch='' prunes=''
	local pair_re='^([a-z_]+)[[:space:]]*=[[:space:]]*("([^"]*)"|true|false|\[[^]]*\])[[:space:]]*$'
	[ -r "$file" ] || vendors_die "cannot read $file"
	while IFS= read -r line || [ -n "$line" ]; do
		lineno=$((lineno + 1))
		case "$line" in
		"" | "#"*) continue ;;
		"[[vendor]]")
			vendors_finish
			name='' path='' upstream='' tag='' commit='' tree='' lic='' fetch='' prunes='' seen=''
			in_entry=1
			continue
			;;
		esac
		[ "$in_entry" -eq 1 ] ||
			vendors_die "$file:$lineno: unexpected line before the first [[vendor]]: $line"
		[[ $line =~ $pair_re ]] || vendors_die "$file:$lineno: cannot read: $line"
		key=${BASH_REMATCH[1]}
		raw=${BASH_REMATCH[2]}
		value=${BASH_REMATCH[3]}
		case " $seen " in
		*" $key "*) vendors_die "$file:$lineno: $key is set twice in one entry" ;;
		esac
		seen="$seen $key"
		# Each key has the TOML type forge's parser expects: a string, the bare
		# boolean `fetch`, or an array of strings. A backslash would be a TOML
		# escape this reader does not decode, so it is refused.
		[[ $raw != *\\* ]] || vendors_die "$file:$lineno: an escape this reader cannot decode: $line"
		case $key in
		name | path | upstream | tag | commit | tree | license | patches | provenance | fetch | prune | subdirs | unused) ;;
		*) vendors_die "$file:$lineno: unknown key $key" ;;
		esac
		case $key in
		fetch)
			case $raw in
			true) fetch=true ;;
			false) ;;
			*) vendors_die "$file:$lineno: fetch is true or false, not $raw" ;;
			esac
			continue
			;;
		prune | subdirs | unused)
			[[ $raw == \[* ]] || vendors_die "$file:$lineno: $key is an array of strings"
			[ "$key" != subdirs ] || continue
			list=${raw:1:${#raw}-2}
			while [[ $list =~ ^[[:space:]]*\"([^\"]*)\"[[:space:]]*(,|$)(.*)$ ]]; do
				item=${BASH_REMATCH[1]}
				list=${BASH_REMATCH[3]}
				[ -n "$item" ] || vendors_die "$file:$lineno: empty $key path"
				validate_rel "$item" "$file:$lineno: $key path"
				if [ "$key" = prune ]; then
					prunes+="$item"$'\n'
				elif [[ $item == */* ]]; then
					vendors_die "$file:$lineno: unused '$item' is not the name of one folder"
				fi
			done
			[[ $list =~ ^[[:space:]]*$ ]] || vendors_die "$file:$lineno: cannot read the $key list: $raw"
			continue
			;;
		esac
		[[ $raw == \"* ]] || vendors_die "$file:$lineno: $key is a string"
		case $key in
		name) name=$value ;;
		path) path=$value ;;
		upstream) upstream=$value ;;
		tag) tag=$value ;;
		commit) commit=$value ;;
		tree) tree=$value ;;
		license) lic=$value ;;
		esac
	done <"$file"
	lineno=$((lineno + 1))
	vendors_finish
	[ "${#vendor_names[@]}" -gt 0 ] || vendors_die "$file names no vendored tree"
}
