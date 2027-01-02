#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Which files of the documents folder does a build or a test read (ADR-877)?
# A branch that changes only documents gets a light CI run, so a file that a
# suite compares with, or a script copies or compiles, must not count as a
# document. This finds the readers instead of keeping a list of them by hand.
#
# Every tracked file that is not markdown, is not in the documents folder and
# is not named in Tools/ci/doc-exempt.txt is searched for paths into that
# folder. A line that is a comment from its first character on is left out;
# everything else counts, a comment behind code too. Each path found is a
# pattern: a part that a variable, a format or a glob fills stands for anything,
# and a path stands for everything that begins with it, so a folder stands for
# its files. More is taken as read, never less.
#
# Tools/ci/doc-exempt.txt names the files that are not searched, each with the
# patterns it does read after its name: a file that only the checks part of the
# gates runs (that part runs in the light run too), a text that nothing runs,
# or a test that builds a made-up tree with the folder's name in it.
# Tools/ci/check-doc-readers.sh holds that list to its word.
#
#   . Tools/ci/doc-readers.sh
#   doc_use FOLDER            the folder to search for: "$doc_docs" or "$doc_probes"
#   doc_patterns ROOT         print the patterns, one a line
#   doc_sources ROOT PATTERN  print `file:line` of what gave a pattern
#   doc_read PATH             true when a pattern of DOC_PATTERNS covers PATH
#
#   Tools/ci/doc-readers.sh [ROOT [probes]]   print the patterns
set -euo pipefail

# doc_use FOLDER: search for paths into this folder from now on. The documents
# folder is the first; the probes that only a Mac runs are searched the same
# way (ADR-875). The names are put together here so that this file names no
# path into either.
doc_use() {
	doc_dir=$1
	doc_token="(^|[^A-Za-z0-9_.-])$doc_dir/[^][:space:]\"'\`()<>|;,&=[\\\\]*"
}
doc_docs=Docs
doc_probes=Tests/probes # a path into Tests, which is not searched for
doc_use "$doc_docs"

# doc_exempt ROOT: the pathspecs that leave the exempt files out.
doc_exempt() {
	local line
	[ -f "$1/Tools/ci/doc-exempt.txt" ] || return 0
	while IFS= read -r line || [ -n "$line" ]; do
		line=${line%%#*}
		read -r line _ <<<"$line"
		[ -z "$line" ] || printf ':(exclude)%s\n' "$line"
	done <"$1/Tools/ci/doc-exempt.txt"
}

# doc_exempt_patterns ROOT: what the exempt files are said to read.
doc_exempt_patterns() {
	local line word words
	[ -f "$1/Tools/ci/doc-exempt.txt" ] || return 0
	while IFS= read -r line || [ -n "$line" ]; do
		line=${line%%#*}
		read -r -a words <<<"$line"
		for word in "${words[@]:1}"; do
			[[ $word != "$doc_dir"/* ]] || printf '%s\n' "$word"
		done
	done <"$1/Tools/ci/doc-exempt.txt"
}

# doc_found ROOT: `file:line:path` for each path into the folder, comments left out.
doc_found() {
	local root=$1 where text rest exempt=() comment='^[[:space:]]*(#|//|/\*|\*|;)'
	mapfile -t exempt < <(doc_exempt "$root")
	while IFS= read -r where; do
		rest=${where#*:}
		text=${rest#*:}
		[[ ! $text =~ $comment ]] || continue
		where=${where%%:*}:${rest%%:*}
		while [[ $text =~ $doc_token ]]; do
			printf '%s:%s\n' "$where" "$doc_dir/${BASH_REMATCH[0]#*"$doc_dir"/}"
			text=${text#*"${BASH_REMATCH[0]}"}
		done
	done < <(git -C "$root" grep -I -nE -e "$doc_token" -- . ':(exclude)*.md' ":(exclude)$doc_docs" \
		":(exclude)$doc_dir" "${exempt[@]}")
}

# doc_pattern TOKEN: the pattern of one path as it stands in a file.
doc_pattern() {
	local t=$1 brace='\$\{[^}]*\}' name='\$[A-Za-z_][A-Za-z0-9_]*' format='%[0-9.-]*[a-z]'
	# What stands before the folder's name is not part of the path.
	t=$doc_dir/${t#*"$doc_dir"/}
	while [[ $t =~ $brace ]]; do t=${t/"${BASH_REMATCH[0]}"/\*}; done
	while [[ $t =~ $name ]]; do t=${t/"${BASH_REMATCH[0]}"/\*}; done
	while [[ $t =~ $format ]]; do t=${t/"${BASH_REMATCH[0]}"/\*}; done
	t=${t//\$/\*}
	t=${t//\{/\*}
	t=${t//\}/\*}
	t=${t//\?/\*}
	# The end of a sentence or of a list is not part of the path.
	while [[ $t == *[.:!\*/] ]]; do t=${t%?}; done
	printf '%s\n' "$t"
}

doc_patterns() {
	local found
	{
		doc_exempt_patterns "$1"
		while IFS= read -r found; do
			doc_pattern "${found#*:*:}"
		done < <(doc_found "$1")
	} | LC_ALL=C sort -u
}

doc_sources() {
	local found
	while IFS= read -r found; do
		[ "$(doc_pattern "${found#*:*:}")" != "$2" ] || printf '%s\n' "${found%:"${found#*:*:}"}"
	done < <(doc_found "$1")
}

# doc_read PATH: DOC_PATTERNS holds the patterns, one a line.
doc_read() {
	local pattern
	while IFS= read -r pattern; do
		[ -n "$pattern" ] || continue
		# shellcheck disable=SC2053 # the pattern is one
		if [[ $1 == $pattern* ]]; then
			# shellcheck disable=SC2034 # for the caller's message
			doc_read_by=$pattern
			return 0
		fi
	done <<<"${DOC_PATTERNS:-}"
	return 1
}

if [ "${BASH_SOURCE[0]}" = "$0" ]; then
	[ "${2:-}" != probes ] || doc_use "$doc_probes"
	doc_patterns "${1:-$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)}"
fi
