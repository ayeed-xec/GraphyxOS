#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Read Tests/host/fuzz-targets.txt and say which targets a fuzz run takes
# (ADR-881), as `matrix={"include":[{"target":"<name>"},...]}` in GITHUB_OUTPUT.
#
#   Tools/ci/fuzz-plan.sh [FILTER...]
#
# A filter is a target's name or a pattern such as `iokit_*`; several may be
# given, also in one word with commas. Without a filter every target is taken.
# FUZZ_EXCEPT names targets, or patterns, that are taken only when a filter
# names them in full: a target with a nightly run of its own, or one that is
# there to try the workflow.
# The list is checked first, whatever the filter: a name twice, a name or an
# entry with other characters than a-z, 0-9, _ and -, a line without sources
# or without a command, or a source the tree lacks is an error, and so is a
# filter that matches nothing. A target whose processes cannot end within one
# job (FUZZ_SECONDS each, FUZZ_PROCESSES at once, 330 minutes) is an error
# that names it, so that its line is split or the seconds are lowered.
set -euo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
list=${FUZZ_LIST:-$root/Tests/host/fuzz-targets.txt}
tree=${FUZZ_TREE:-$root}
seconds=${FUZZ_SECONDS:-60}
processes=${FUZZ_PROCESSES:-4}

die() {
	echo "fuzz-plan: $*" >&2
	exit 1
}
[[ $seconds =~ ^[1-9][0-9]*$ ]] || die "the seconds are not a number: '$seconds'"
[ -r "$list" ] || die "cannot read $list"

filters=()
for word in "$@"; do
	IFS=', ' read -r -a parts <<<"$word"
	filters+=("${parts[@]}")
done

names=" "
taken=()
matched=" "
number=0
while IFS= read -r line || [ -n "$line" ]; do
	number=$((number + 1))
	case $line in "" | \#*) continue ;; esac
	read -r name entries sources command <<<"$line"
	where="$list:$number"
	[[ $name =~ ^[a-z0-9_-]+$ ]] || die "$where: '$name' is not a target's name"
	case $names in *" $name "*) die "$where: target '$name' is there twice" ;; esac
	names+="$name "
	if [ -z "$entries" ] || [ -z "$sources" ] || [ -z "$command" ]; then
		die "$where: a line is: target, entries, sources, command"
	fi
	IFS=, read -r -a entry_list <<<"$entries"
	for entry in "${entry_list[@]}"; do
		[[ $entry =~ ^[a-z0-9_-]+$ ]] || die "$where: '$entry' is not an entry's name"
	done
	IFS=, read -r -a source_list <<<"$sources"
	for path in "${source_list[@]}"; do
		[ -e "$tree/$path" ] || die "$where: the tree has no '$path'"
	done
	excepted=no
	for pattern in ${FUZZ_EXCEPT:-}; do
		# shellcheck disable=SC2254 # a pattern is meant
		case $name in $pattern) excepted=yes ;; esac
	done
	if [ "$excepted" = yes ]; then
		take=no
		for index in "${!filters[@]}"; do
			if [ "${filters[$index]}" = "$name" ]; then
				take=yes
				matched+="$index "
			fi
		done
		[ "$take" = yes ] || continue
	elif [ "${#filters[@]}" -ne 0 ]; then
		take=no
		for index in "${!filters[@]}"; do
			# shellcheck disable=SC2254 # a pattern is meant
			case $name in
			${filters[$index]})
				take=yes
				matched+="$index "
				;;
			esac
		done
		[ "$take" = yes ] || continue
	fi
	each=$((processes / ${#entry_list[@]}))
	[ "$each" -ge 1 ] || each=1
	waves=$(((${#entry_list[@]} * each + processes - 1) / processes))
	[ $((waves * seconds)) -le 19800 ] ||
		die "$where: target '$name' needs $waves times $seconds seconds, more than one job has; split its line or lower the seconds"
	taken+=("$name")
done <"$list"
for index in "${!filters[@]}"; do
	case $matched in *" $index "*) ;; *) die "the filter '${filters[$index]}' matches no target" ;; esac
done
[ "${#taken[@]}" -ne 0 ] || die "$list names no target"

matrix='{"include":['
for name in "${taken[@]}"; do matrix+="{\"target\":\"$name\"},"; done
matrix=${matrix%,}']}'
echo "fuzz-plan: ${#taken[@]} targets: ${taken[*]}"
if [ -n "${GITHUB_OUTPUT:-}" ]; then
	echo "matrix=$matrix" >>"$GITHUB_OUTPUT"
else
	echo "matrix=$matrix"
fi
