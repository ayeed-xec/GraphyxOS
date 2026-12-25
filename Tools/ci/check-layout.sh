#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The tree holds only the layout of Docs/DESIGN.md 3.2 (ADR-30): a directory
# exists because a component, a tool or a test in it is built or run, never
# because someone may want it later. Tools/ci/layout.txt is that layout in the
# form this gate reads, and the two are checked against each other, so a
# directory can be added in one place and not the other.
#
# The gate refuses, each with the offending path named:
#   - a top-level or declared-child directory that layout.txt does not declare;
#   - a comp without metadata in Manifests/<name>/, and a manifest.toml,
#     _PROVENANCE or upstream/ in the folder itself (ADR-71);
#   - a Manifests/<name>/ that belongs to no declared component;
#   - a tool without manifest.toml, and a manifest.toml in a dir;
#   - a new directory that already exists;
#   - a Legacy path anywhere in the tree, which is never how the old tree is
#     named: it is read from history as old:<path> at commit 5112c72bc;
#   - a declared directory the prose of section 3.2 never names.
#
# It runs under bash 3.2, the shell macOS ships: the declaration and the
# directory set live in two files in a temporary directory, never in associative
# arrays, so a developer sees the verdict CI sees instead of a gate that stops at
# its first line and exits 0.
#
# Tests/gates/planted.sh plants each of those defects in a throwaway tree and
# requires this gate to fail on it.
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

if ! command -v git >/dev/null 2>&1; then
	echo "error: git is required for the layout gate but was not found." >&2
	exit 1
fi

table=Tools/ci/layout.txt
doc=Docs/DESIGN.md
status=0

err() {
	echo "error: $*" >&2
	status=1
}

if [ ! -f "$table" ]; then
	echo "error: $table is missing; the layout gate has nothing to check against." >&2
	echo "layout gate: FAILED"
	exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/layout.XXXXXX") || {
	echo "error: the layout gate cannot create a temporary directory." >&2
	exit 1
}
case $tmp in
*/layout.*) trap 'rm -rf "$tmp"' EXIT ;;
*)
	echo "error: mktemp gave an unexpected path: $tmp" >&2
	exit 1
	;;
esac

kinds=$tmp/kinds # one "<path><TAB><kind>" line per declared directory
dirs=$tmp/dirs   # every directory that holds at least one tracked file
: >"$kinds"
: >"$dirs"

# kind_of <path>: prints the declared kind, fails when the path is undeclared.
kind_of() {
	while IFS= read -r record; do
		if [ "${record%%$'\t'*}" = "$1" ]; then
			printf '%s\n' "${record#*$'\t'}"
			return 0
		fi
	done <"$kinds"
	return 1
}

# present <path>: succeeds when a tracked file lives under <path>.
present() {
	grep -F -x -q -e "$1" -- "$dirs"
}

# Read the declaration. A malformed line is an error rather than a skip: a
# typo in the kind would otherwise silently stop a directory being checked.
declared=()
n=0

# declared_find <path>: its number in declared, or failure.
declared_find() {
	local d=0
	while [ "$d" -lt "${#declared[@]}" ]; do
		if [ "${declared[$d]}" = "$1" ]; then
			printf '%s' "$d"
			return 0
		fi
		d=$((d + 1))
	done
	return 1
}

while IFS= read -r line || [ -n "$line" ]; do
	n=$((n + 1))
	case $line in
	'' | '#'*) continue ;;
	esac
	kind='' path='' extra=''
	read -r kind path extra <<<"$line"
	if [ -z "$path" ] || [ -n "$extra" ]; then
		err "$table:$n: expected '<kind> <path>' and nothing else: $line"
		continue
	fi
	case $kind in
	dir | group | comp | tool | part | new) ;;
	*)
		err "$table:$n: unknown kind '$kind' (dir, group, comp, tool, part or new)"
		continue
		;;
	esac
	case $path in
	/* | */ | *//* | *..* | *[[:space:]]*)
		err "$table:$n: not a clean tree-relative path: $path"
		continue
		;;
	esac
	if kind_of "$path" >/dev/null; then
		err "$table:$n: $path is declared twice"
		continue
	fi
	printf '%s\t%s\n' "$path" "$kind" >>"$kinds"
	declared+=("$path")
	declared_kind+=("$kind")
done <"$table"

if [ "${#declared[@]}" -eq 0 ]; then
	echo "error: $table declares no directory at all; the gate cannot check anything." >&2
	echo "layout gate: FAILED"
	exit 1
fi

# Every directory that holds at least one tracked file, plus a Legacy check over
# the tracked paths themselves. Tracked files, not the working tree: a half-built
# directory the author has not added yet is not the tree.
while IFS= read -r -d '' f; do
	case "/$f/" in
	*/Legacy/*)
		err "$f: a Legacy path; the old tree lives only in history at 5112c72bc, named old:<path>"
		;;
	esac
	p=$f
	while [[ $p == */* ]]; do
		p=${p%/*}
		printf '%s\n' "$p" >>"$dirs"
	done
done < <(git ls-files -z)
sort -u -o "$dirs" "$dirs"

if [ ! -s "$dirs" ]; then
	echo "error: git ls-files reported no tracked directory; the gate cannot see the tree." >&2
	echo "layout gate: FAILED"
	exit 1
fi

# A top-level directory the layout does not declare. Dot directories and the
# generated build tree are repository infrastructure, not product layout.
while IFS= read -r d; do
	[[ $d == */* ]] && continue
	[[ $d == .* ]] && continue
	[[ $d == build ]] && continue
	if ! kind_of "$d" >/dev/null; then
		err "$d/ is a top-level directory $table does not declare; add it there and in Docs/DESIGN.md 3.2, or put the work in a directory that exists"
	fi
done <"$dirs"

for d in "${declared[@]}"; do
	kind=$(kind_of "$d")

	# Existence, and the manifest each kind requires or forbids.
	case $kind in
	new)
		if present "$d"; then
			err "$d/ is declared new but exists; declare it comp or group now that it holds code"
		fi
		;;
	comp)
		meta=Manifests/${d##*/}
		if [ ! -f "$meta/manifest.toml" ] && [ ! -f "$meta/PROVENANCE" ]; then
			err "$d/ is declared a component but has no $meta/manifest.toml"
		fi
		for f in manifest.toml _PROVENANCE upstream; do
			if [ -e "$d/$f" ]; then
				err "$d/$f: a component folder is the project root; its metadata goes in $meta/ (ADR-71)"
			fi
		done
		;;
	tool)
		if [ ! -f "$d/manifest.toml" ]; then
			err "$d/ is declared a tool but has no manifest.toml"
		fi
		;;
	group)
		if [ ! -d "$d" ]; then
			err "$d/ is declared but absent; declare it new if no component has needed it yet"
		fi
		;;
	dir)
		if [ ! -d "$d" ]; then
			err "$d/ is declared but absent; declare it new if no component has needed it yet"
		elif [ -f "$d/manifest.toml" ]; then
			err "$d/ holds manifest.toml, so forge builds it: declare it comp, not dir"
		fi
		;;
	part)
		if [ -f "$d/manifest.toml" ]; then
			err "$d/ is declared a non-component subtree but holds manifest.toml: declare it comp"
		fi
		;;
	esac

	# Every direct child present in the tree is declared. A component holds its
	# project's own contents, and a part subtree holds tests and build steps
	# named by the globs of gates.sh rather than one line each here.
	case $kind in part | comp | tool) continue ;; esac
	while IFS= read -r c; do
		[[ $c == "$d"/* ]] || continue
		rest=${c#"$d"/}
		[[ $rest == */* ]] && continue
		kind_of "$c" >/dev/null && continue
		if [ "$d" = Manifests ]; then
			grep -q "/$rest"$'\t'"comp\$" "$kinds" ||
				err "$c/ is metadata for no component $table declares"
			continue
		fi
		err "$c/ is a directory $table does not declare (under $d/); declare it there and in Docs/DESIGN.md 3.2"
	done <"$dirs"
done

# The prose and the table are two copies of one layout, so check them against
# each other: a directory named in one place only is caught here.
section=''
in_section=0
while IFS= read -r line || [ -n "$line" ]; do
	case $line in
	'### 3.2 '*) in_section=1; continue ;;
	'### '*) in_section=0 ;;
	esac
	if [ "$in_section" -eq 1 ]; then
		section+="$line"$'\n'
	fi
done <"$doc"
if [ -z "$section" ]; then
	err "$doc: section 3.2 is missing, so the layout has no prose to agree with"
else
	for d in "${declared[@]}"; do
		name=${d##*/}
		case $section in
		*"$name"*) ;;
		*) err "$doc 3.2 never names '$name' ($d); the prose and $table disagree" ;;
		esac
	done
fi

if [ "$status" -ne 0 ]; then
	echo "layout gate: FAILED"
	exit 1
fi
echo "layout gate: OK"
