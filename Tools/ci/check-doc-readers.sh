#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A branch that changes only documents gets a light CI run (ADR-877), and
# Tools/ci/doc-readers.sh says which files of the documents folder are no
# documents because a build or a test reads them. This gate holds what that
# search rests on:
#
#   - every line of Tools/ci/doc-exempt.txt names a tracked file; a script
#     there without patterns is run by Tools/ci/gates.sh, and only inside the
#     checks part, which the light run runs; a file there that is no script is
#     not a program;
#   - no file outside that list names the folder alone, as a word of its own in
#     quotes, so that a path into it is put together where the search cannot
#     see it;
#   - no pattern covers the whole folder: then every change would count as
#     read and the light run would never happen, silently.
#
#   Tools/ci/check-doc-readers.sh
#
# DOC_ROOT names another tree, for tests.
set -euo pipefail

root=${DOC_ROOT:-$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)}
# shellcheck source=Tools/ci/doc-readers.sh
. "$(CDPATH="" cd -- "$(dirname -- "$0")" && pwd)/doc-readers.sh"
list=$root/Tools/ci/doc-exempt.txt
gates=$root/Tools/ci/gates.sh
faults=0
fault() {
	echo "error: $*" >&2
	faults=$((faults + 1))
}

# in_checks_only SCRIPT: gates.sh runs the script, and only in the checks part.
in_checks_only() {
	local line part='' seen=0 lint='^(for f in |shellcheck )' open='^if part (.*); then$'
	while IFS= read -r line || [ -n "$line" ]; do
		if [[ $line =~ $open ]]; then
			part=${BASH_REMATCH[1]}
			continue
		fi
		if [ "$line" = "fi # part" ]; then
			part=''
			continue
		fi
		[[ $line == *"$1"* ]] || continue
		[[ ! $line =~ $lint ]] || continue
		[[ ! $line =~ ^[[:space:]]*# ]] || continue
		seen=1
		[ "$part" = checks ] || return 1
	done <"$gates"
	[ "$seen" -eq 1 ]
}

[ -f "$list" ] || fault "$list is missing"
count=0
if [ -f "$list" ]; then
	while IFS= read -r line || [ -n "$line" ]; do
		line=${line%%#*}
		read -r -a words <<<"$line"
		[ "${#words[@]}" -gt 0 ] || continue
		count=$((count + 1))
		file=${words[0]}
		if ! git -C "$root" ls-files --error-unmatch -- "$file" >/dev/null 2>&1; then
			fault "$list: $file is not a tracked file"
			continue
		fi
		for word in "${words[@]:1}"; do
			[[ $word == "$doc_docs"/?* ]] || [[ $word == "$doc_probes"/?* ]] ||
				fault "$list: $file: '$word' is not a path into $doc_docs/ or $doc_probes/"
		done
		[ "${#words[@]}" -eq 1 ] || continue
		case $file in
		*.sh)
			in_checks_only "$file" ||
				fault "$list: $file has no patterns, but Tools/ci/gates.sh does not run it in the checks part alone; say what it reads"
			;;
		*)
			IFS= read -r first <"$root/$file" || first=''
			if [ -x "$root/$file" ] || [[ $first == '#!'* ]]; then
				fault "$list: $file is a program; say what it reads, or let the search read it"
			fi
			;;
		esac
	done <"$list"
fi

mapfile -t exempt < <(doc_exempt "$root")
alone="(^|[^A-Za-z0-9_./-])[\"']${doc_docs}[\"']"
while IFS= read -r where; do
	[ -z "$where" ] || fault "${where%%:*}:$(cut -d: -f2 <<<"$where"): names $doc_docs alone; write the path in one piece, so that the light run knows what is read"
done < <(git -C "$root" grep -I -nE -e "$alone" -- . ':(exclude)*.md' ":(exclude)$doc_docs" "${exempt[@]}" || true)

total=0
for folder in "$doc_docs" "$doc_probes"; do
	doc_use "$folder"
	patterns=$(doc_patterns "$root")
	while IFS= read -r pattern; do
		[ -n "$pattern" ] || continue
		total=$((total + 1))
		case $pattern in
		"$doc_dir" | "$doc_dir"/\* | "$doc_dir"\* | \*)
			fault "the pattern '$pattern' covers all of $doc_dir/, so no change there would get a light run; it comes from:"
			doc_sources "$root" "$pattern" >&2
			;;
		esac
	done <<<"$patterns"
done
doc_use "$doc_docs"

if [ "$faults" -ne 0 ]; then
	echo "check-doc-readers: $faults faults" >&2
	exit 1
fi
echo "check-doc-readers: $total patterns read by builds and tests, $count files exempt"
