#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Fuzz one target of Tests/host/fuzz-targets.txt and count its hours (ADR-881).
#
#   Tools/ci/fuzz-run.sh <target>
#
# A line of the list is: target, entries (with commas), the sources its hours
# hold for (with commas), and the command that builds it. The command is run
# with FUZZ_OUT set to a new folder and must leave there, for each entry,
#   <entry>         a libFuzzer program
#   <entry>.seeds/  optional: inputs to start from
#   <entry>.flags   optional: one line of further libFuzzer flags
#   <entry>.env     optional: lines NAME=VALUE for the program's environment
# The command only builds. This script runs the programs, so that what a
# fuzzer prints is handled in one place.
#
# The repository is public, so a finding must not be seen: what the programs
# print goes to files and never to the log, an input that fails is written to
# FUZZ_FOUND, which the workflow keeps in a cache and uploads nowhere, and the
# log says only that the target needs a look. The kept corpus holds no such
# input: libFuzzer writes those to the other folder. A target whose command
# fails, or leaves a program out, "did not build": that is said in other words
# and with another exit status (3), so that it is not taken for a finding.
#
# Hours are processor time, user and system, of the fuzzing processes. They
# add up over runs in hours.tsv beside the kept corpus, and only rows with the
# same hash count: the hash is of the line of the list and of the sources it
# names, as the commit has them. A changed source starts the sum anew and
# keeps the corpus.
#
# Environment:
#   FUZZ_SECONDS    seconds for each process (60)
#   FUZZ_PROCESSES  processes at once (4)
#   FUZZ_ROOT       work folder (build/fuzz); <target>/save is what to keep
#   FUZZ_FOUND      folder of failing inputs (build/fuzz-found)
#   FUZZ_REPLAY     1: run no fuzzer; give the kept failing inputs to the
#                   programs of this commit and count those that still fail
#   FUZZ_CERT       a certificate; with it a finding is also sealed for its
#                   holder into FUZZ_ROOT/../fuzz-sealed (Tools/ci/fuzz-findings.pem)
#   FUZZ_LIST       the list, for tests
#   FUZZ_RUN        a name for this run (run id and attempt, or the time)
set -euo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
list=${FUZZ_LIST:-$root/Tests/host/fuzz-targets.txt}
target=${1:?usage: fuzz-run.sh <target>}
seconds=${FUZZ_SECONDS:-60}
processes=${FUZZ_PROCESSES:-4}
base=${FUZZ_ROOT:-$root/build/fuzz}
found_base=${FUZZ_FOUND:-$root/build/fuzz-found}
run=${FUZZ_RUN:-${GITHUB_RUN_ID:-local}-${GITHUB_RUN_ATTEMPT:-$(date +%s)}}
cert=${FUZZ_CERT:-$root/Tools/ci/fuzz-findings.pem}

die() {
	echo "fuzz-run: $*" >&2
	exit 2
}
[[ $seconds =~ ^[1-9][0-9]*$ ]] || die "FUZZ_SECONDS is not a number: '$seconds'"
[[ $processes =~ ^[1-9][0-9]*$ ]] || die "FUZZ_PROCESSES is not a number: '$processes'"

entries=""
sources=""
command=""
line=""
while IFS= read -r line || [ -n "$line" ]; do
	case $line in "" | \#*) continue ;; esac
	read -r name entries sources command <<<"$line"
	[ "$name" != "$target" ] || break
	entries=""
done <"$list"
[ -n "$entries" ] || die "no target '$target' in $list"
[ -n "$command" ] || die "target '$target' has no command"
IFS=, read -r -a entry_list <<<"$entries"
IFS=, read -r -a source_list <<<"$sources"

# The hash of what the hours hold for. A source that differs from the commit
# gives no hash that a later run could meet again.
hash_text=$line
for path in "${source_list[@]}"; do
	object=$(git -C "$root" rev-parse --verify --quiet "HEAD:$path") ||
		die "target '$target': the commit has no '$path'"
	hash_text+=" $path=$object"
done
hash=$(printf '%s' "$hash_text" | git hash-object --stdin)
hash=${hash:0:16}
if [ -n "$(git -C "$root" status --porcelain -- "${source_list[@]}" 2>/dev/null)" ]; then
	hash=changed-$run
fi

work=$base/$target
kept=$work/kept
save=$work/save
mkdir -p "$work"
# What the cache gave back lies where it was saved from: it becomes the corpus
# to read, and a new folder to save is written.
if [ -d "$save" ] && [ ! -e "$kept" ]; then
	mv "$save" "$kept"
fi
[ ! -e "$save" ] || die "$save is there already; a run needs a new FUZZ_ROOT"
mkdir -p "$kept" "$save"
out=$(mktemp -d "$work/run.XXXXXX")
mkdir "$out/bin" "$out/private" "$out/state"
found=$found_base/$target/$run

echo "fuzz-run: target $target, entries ${entry_list[*]}, hash $hash"
echo "fuzz-run: building with: $command"
# not_built WHY: the last line of a run whose target could not be fuzzed.
not_built() {
	echo "fuzz-run: $1" >&2
	echo "::error::fuzz target $target did not build"
	exit 3
}
(cd "$root" && FUZZ_OUT="$out/bin" bash -c "$command") || not_built "the command of $target failed"
for entry in "${entry_list[@]}"; do
	[ -x "$out/bin/$entry" ] || not_built "the command left no program $entry in FUZZ_OUT"
done

# entry_flags ENTRY: sets flags to the further libFuzzer flags of the entry,
# and settings to the program's environment as words for env.
entry_flags() {
	local text
	flags=()
	settings=()
	if [ -f "$out/bin/$1.flags" ]; then
		read -r -a flags <"$out/bin/$1.flags" || true
	fi
	if [ -f "$out/bin/$1.env" ]; then
		while IFS= read -r text || [ -n "$text" ]; do
			case $text in [A-Za-z_]*=*) settings+=("$text") ;; esac
		done <"$out/bin/$1.env"
	fi
}

if [ "${FUZZ_REPLAY:-0}" = 1 ]; then
	kept_inputs=0
	failing=0
	for entry in "${entry_list[@]}"; do
		entry_flags "$entry"
		for input in "$found_base/$target"/*/"$entry"/*; do
			[ -f "$input" ] || continue
			case ${input##*/} in crash-* | leak-* | timeout-* | oom-*) ;; *) continue ;; esac
			kept_inputs=$((kept_inputs + 1))
			env "${settings[@]}" "$out/bin/$entry" "${flags[@]}" "$input" \
				>"$out/private/replay.$kept_inputs.log" 2>&1 ||
				failing=$((failing + 1))
		done
	done
	echo "fuzz-replay: target=$target kept=$kept_inputs still-failing=$failing"
	if [ "$failing" -ne 0 ]; then
		echo "::error::fuzz target $target needs a look: $failing kept inputs still fail"
		exit 1
	fi
	exit 0
fi

# one ENTRY NUMBER: one fuzzing process. Its time goes to a file as
# "real user system", its status to another when it is not 0.
one() {
	local entry=$1 number=$2 seeds=()
	entry_flags "$entry"
	[ ! -d "$out/bin/$entry.seeds" ] || seeds=("$out/bin/$entry.seeds")
	mkdir -p "$out/cwd/$entry.$number"
	cd "$out/cwd/$entry.$number"
	TIMEFORMAT='%R %U %S'
	{
		time env "${settings[@]}" "$out/bin/$entry" -max_total_time="$seconds" -print_final_stats=1 \
			-artifact_prefix="$found/$entry/" "${flags[@]}" \
			"$work/corpus/$entry" "$kept/$entry" "${seeds[@]}" \
			>"$out/private/$entry.$number.log" 2>&1 || echo "$?" >"$out/state/$entry.$number.status"
	} 2>"$out/state/$entry.$number.time"
}

each=$((processes / ${#entry_list[@]}))
[ "$each" -ge 1 ] || each=1
cpus=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
running=0
for entry in "${entry_list[@]}"; do
	mkdir -p "$work/corpus/$entry" "$kept/$entry" "$found/$entry"
	for ((number = 1; number <= each; number++)); do
		if [ "$running" -ge "$processes" ]; then
			wait -n || true
			running=$((running - 1))
		fi
		one "$entry" "$number" &
		running=$((running + 1))
	done
done
wait

# milli TEXT: "12.345" as thousandths, in value.
milli() {
	local whole=${1%%.*} part=${1#*.}
	[ "$part" != "$1" ] || part=0
	part=${part}000
	value=$((10#${whole:-0} * 1000 + 10#${part:0:3}))
}

# hours MILLISECONDS: as hours with two places, in value.
hours() {
	local hundredths=$((($1 + 18000) / 36000))
	value=$((hundredths / 100)).$(printf '%02d' $((hundredths % 100)))
}

[ ! -f "$kept/hours.tsv" ] || cp "$kept/hours.tsv" "$save/hours.tsv"
needs_look=0
summary=${GITHUB_STEP_SUMMARY:-/dev/null}
{
	echo "### fuzz target \`$target\`"
	echo
	echo "| entry | processes | process-hours, this run | executions, this run | process-hours so far | executions so far | runs |"
	echo "|---|---|---|---|---|---|---|"
} >>"$summary"
total_cpu=0
total_wall=0
for entry in "${entry_list[@]}"; do
	cpu=0
	wall=0
	executions=0
	for ((number = 1; number <= each; number++)); do
		real=0 user=0 system=0
		read -r real user system <"$out/state/$entry.$number.time" || true
		milli "$user"
		cpu=$((cpu + value))
		milli "$system"
		cpu=$((cpu + value))
		milli "$real"
		wall=$((wall + value))
		while IFS= read -r text; do
			if [[ $text =~ ^stat::number_of_executed_units:\ +([0-9]+)$ ]]; then
				executions=$((executions + BASH_REMATCH[1]))
			fi
		done <"$out/private/$entry.$number.log"
		[ ! -f "$out/state/$entry.$number.status" ] || needs_look=1
	done
	for input in "$found/$entry"/*; do
		[ -f "$input" ] || continue
		case ${input##*/} in crash-* | leak-* | timeout-* | oom-*) needs_look=1 ;; esac
	done
	total_cpu=$((total_cpu + cpu))
	total_wall=$((total_wall + wall))
	printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$hash" "$entry" "$each" "$wall" "$cpu" "$executions" "$run" \
		>>"$save/hours.tsv"
	sum_cpu=0
	sum_executions=0
	runs=0
	while IFS=$'\t' read -r row_hash row_entry _ _ row_cpu row_executions _; do
		if [ "$row_hash" != "$hash" ] || [ "$row_entry" != "$entry" ]; then
			continue
		fi
		sum_cpu=$((sum_cpu + row_cpu))
		sum_executions=$((sum_executions + row_executions))
		runs=$((runs + 1))
	done <"$save/hours.tsv"
	hours "$cpu"
	run_hours=$value
	hours "$sum_cpu"
	echo "fuzz-hours: target=$target entry=$entry hash=$hash processes=$each run_hours=$run_hours run_executions=$executions total_hours=$value total_executions=$sum_executions runs=$runs"
	echo "| $entry | $each | $run_hours | $executions | $value | $sum_executions | $runs |" >>"$summary"
done

# Processor time against the time that passed: under 0.9 the processes waited
# for a processor, and the hours are less than processes times duration.
share=100
[ "$total_wall" -eq 0 ] || share=$((total_cpu * 100 / total_wall))
at_once=$((${#entry_list[@]} * each))
[ "$at_once" -le "$processes" ] || at_once=$processes
shared=no
if [ "$at_once" -gt "$cpus" ] || [ "$share" -lt 90 ]; then
	shared=yes
fi
note="fuzz-run: target=$target hash=$hash processors=$cpus processes-at-once=$at_once processor-time-per-process-second=$((share / 100)).$(printf '%02d' $((share % 100))) processes-shared-processors=$shared"
echo "$note"
{
	echo
	echo "Hash \`$hash\`. ${note#fuzz-run: }. Hours are processor time and count only runs with this hash."
	echo
} >>"$summary"

# The corpus to keep: what this run and the earlier ones found, without
# inputs that add nothing. A merge that does not end in time keeps both as
# they are.
for entry in "${entry_list[@]}"; do
	mkdir -p "$save/$entry"
	entry_flags "$entry"
	if ! timeout "${FUZZ_MERGE_SECONDS:-900}" env "${settings[@]}" "$out/bin/$entry" -merge=1 "${flags[@]}" \
		"$save/$entry" "$work/corpus/$entry" "$kept/$entry" >"$out/private/$entry.merge.log" 2>&1; then
		cp -n "$work/corpus/$entry"/* "$kept/$entry"/* "$save/$entry"/ 2>/dev/null || true
		echo "fuzz-run: the corpus of $entry was not merged and is kept whole"
	fi
done

if [ "$needs_look" -ne 0 ]; then
	# What the processes printed stays with the inputs, out of the log.
	mkdir -p "$found/logs"
	cp "$out/private"/*.log "$found/logs"/
	if [ -f "$cert" ] && command -v openssl >/dev/null 2>&1; then
		sealed=$(dirname "$base")/fuzz-sealed
		mkdir -p "$sealed"
		tar -C "$found_base/$target" -cf "$out/private/found.tar" "$run"
		openssl cms -encrypt -binary -aes-256-cbc -outform DER \
			-in "$out/private/found.tar" -out "$sealed/$target-$run.cms" "$cert"
		echo "fuzz-run: the finding is sealed for the holder of the certificate"
	fi
	[ -z "${GITHUB_OUTPUT:-}" ] || echo "found=true" >>"$GITHUB_OUTPUT"
	echo "::error::fuzz target $target needs a look"
	exit 1
fi
echo "fuzz-run: target $target ended without a finding"
