#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# CI runs the gates and the boot tests as parallel jobs (ADR-871, ADR-872). A
# step or a test that is in no job would be lost without a sound, so this gate
# holds the three files to each other:
#
#   - Tools/ci/gates.sh: every `step` stands in one `if part <names>; then` block
#     that ends at `fi # part`, blocks do not nest, and each name is a known part;
#   - .github/workflows/ci.yml: the `part:` list of the gates job names every
#     part of gates.sh, and no other; its `tests:I/N` entries are every shard of
#     one N, each once;
#   - Tests/boot/ci-groups.txt: the `group:` list of the boot job names every
#     group of the file but `none`, and no other; every command is a script that
#     is there, and every Tests/boot/smoke*.sh is in a line.
#
# Exit: 0 when all of it holds, 1 and one line a fault otherwise.
#
# CI_PARTS_GATES, CI_PARTS_WORKFLOW, CI_PARTS_GROUPS and CI_PARTS_BOOT name
# other files and another Tests/boot, for Tests/gates/check-ci-parts-test.sh.
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
gates=${CI_PARTS_GATES:-$root/Tools/ci/gates.sh}
workflow=${CI_PARTS_WORKFLOW:-$root/.github/workflows/ci.yml}
groups=${CI_PARTS_GROUPS:-$root/Tests/boot/ci-groups.txt}
boot=${CI_PARTS_BOOT:-$root/Tests/boot}

faults=0
fault() {
	echo "error: $*" >&2
	faults=$((faults + 1))
}
for file in "$gates" "$workflow" "$groups"; do
	[ -r "$file" ] || {
		echo "error: cannot read $file" >&2
		exit 1
	}
done

known=" setup checks tests tree kernel-x86_64 kernel-arm64 "

# The parts gates.sh has steps in.
declare -A in_gates=()
open=0
lineno=0
steps=0
while IFS= read -r line || [ -n "$line" ]; do
	lineno=$((lineno + 1))
	if [[ $line =~ ^if\ part\ ([a-z0-9_\ -]+)\;\ then$ ]]; then
		[ "$open" -eq 0 ] || fault "$gates:$lineno: a part block opens inside the one of line $open"
		open=$lineno
		read -r -a names <<<"${BASH_REMATCH[1]}"
		for name in "${names[@]}"; do
			case $known in
			*" $name "*) in_gates[$name]=1 ;;
			*) fault "$gates:$lineno: '$name' is not a part" ;;
			esac
		done
	elif [[ $line =~ ^[[:space:]]*if\ part\  ]]; then
		fault "$gates:$lineno: a part block starts at the margin and names its parts plainly"
	elif [ "$line" = "fi # part" ]; then
		[ "$open" -ne 0 ] || fault "$gates:$lineno: 'fi # part' closes no block"
		open=0
	elif [[ $line =~ ^[[:space:]]*step\ \" ]]; then
		steps=$((steps + 1))
		[ "$open" -ne 0 ] || fault "$gates:$lineno: this step is in no part: $line"
	fi
done <"$gates"
[ "$open" -eq 0 ] || fault "$gates:$open: this part block is not closed by 'fi # part'"
[ "$steps" -gt 0 ] || fault "$gates: no step found"

# matrix_list KEY: the entries of the one `KEY: [a, b, ...]` line of the workflow, one a line.
matrix_list() {
	local key=$1 line found=0 entry
	while IFS= read -r line || [ -n "$line" ]; do
		[[ $line =~ ^[[:space:]]+$key:\ \[(.*)\][[:space:]]*$ ]] || continue
		found=$((found + 1))
		IFS=, read -r -a entries <<<"${BASH_REMATCH[1]}"
		for entry in "${entries[@]}"; do
			entry=${entry//[[:space:]]/}
			entry=${entry//\'/}
			entry=${entry//\"/}
			printf '%s\n' "$entry"
		done
	done <"$workflow"
	[ "$found" -eq 1 ] || {
		echo "error: $workflow has $found lines '$key: [...]', expected one" >&2
		return 1
	}
}

declare -A in_jobs=()
declare -A shards=()
shard_count=''
if entries_text=$(matrix_list part); then
	while IFS= read -r entry; do
		if [[ $entry =~ ^tests:([0-9]+)/([0-9]+)$ ]]; then
			index=${BASH_REMATCH[1]}
			count=${BASH_REMATCH[2]}
			[ -z "$shard_count" ] || [ "$shard_count" = "$count" ] ||
				fault "$workflow: shards of $shard_count and of $count tests lists are mixed"
			shard_count=$count
			[ -z "${shards[$index]:-}" ] || fault "$workflow: shard $entry is run twice"
			shards[$index]=1
			in_jobs[tests]=1
		else
			[ -z "${in_jobs[$entry]:-}" ] || fault "$workflow: part $entry is run twice"
			in_jobs[$entry]=1
		fi
	done <<<"$entries_text"
else
	faults=$((faults + 1))
fi
for name in "${!in_gates[@]}"; do
	[ "$name" = setup ] || [ -n "${in_jobs[$name]:-}" ] ||
		fault "$workflow: no job runs part '$name' of $gates"
done
for name in "${!in_jobs[@]}"; do
	[ -n "${in_gates[$name]:-}" ] || fault "$workflow: part '$name' has no step in $gates"
done
if [ -n "$shard_count" ]; then
	[ "$shard_count" -gt 0 ] || fault "$workflow: tests shards of 0"
	for ((index = 0; index < shard_count; index++)); do
		[ -n "${shards[$index]:-}" ] || fault "$workflow: no job runs shard tests:$index/$shard_count"
	done
	for index in "${!shards[@]}"; do
		[ "$index" -lt "$shard_count" ] || fault "$workflow: tests:$index/$shard_count is no shard"
	done
fi

# The boot groups.
declare -A in_list=()
declare -A listed=()
lineno=0
while IFS= read -r line || [ -n "$line" ]; do
	lineno=$((lineno + 1))
	[[ $line =~ ^[[:space:]]*(#.*)?$ ]] && continue
	read -r -a words <<<"$line"
	if [ "${#words[@]}" -lt 2 ]; then
		fault "$groups:$lineno: not a '<group> <command>' line"
		continue
	fi
	in_list[${words[0]}]=1
	script=''
	for word in "${words[@]:1}"; do
		[[ $word =~ ^[A-Za-z_][A-Za-z0-9_]*= ]] && continue
		script=$word
		break
	done
	case $script in
	Tests/boot/*.sh)
		name=${script#Tests/boot/}
		[ -f "$boot/$name" ] || fault "$groups:$lineno: there is no $script"
		listed[$name]=1
		;;
	*) fault "$groups:$lineno: the command is not a script under Tests/boot: $line" ;;
	esac
done <"$groups"

declare -A boot_jobs=()
if entries_text=$(matrix_list group); then
	while IFS= read -r entry; do
		[ -z "${boot_jobs[$entry]:-}" ] || fault "$workflow: boot group $entry is run twice"
		boot_jobs[$entry]=1
	done <<<"$entries_text"
else
	faults=$((faults + 1))
fi
for name in "${!in_list[@]}"; do
	[ "$name" = none ] || [ -n "${boot_jobs[$name]:-}" ] ||
		fault "$workflow: no job runs boot group '$name' of $groups"
done
for name in "${!boot_jobs[@]}"; do
	[ "$name" != none ] || fault "$workflow: 'none' is the group of what no job runs"
	[ -n "${in_list[$name]:-}" ] || fault "$workflow: boot group '$name' has no test in $groups"
done
for path in "$boot"/smoke*.sh; do
	[ -f "$path" ] || continue
	name=${path##*/}
	[ -n "${listed[$name]:-}" ] || fault "Tests/boot/$name is in no line of $groups"
done

if [ "$faults" -ne 0 ]; then
	echo "check-ci-parts: $faults faults" >&2
	exit 1
fi
echo "check-ci-parts: $steps steps in ${#in_gates[@]} parts, ${shard_count:-0} test shards, ${#listed[@]} boot scripts in ${#boot_jobs[@]} groups"
