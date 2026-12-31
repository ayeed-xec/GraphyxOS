#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare two sets of libcc_kext bench runs and fail when a primitive got more
# than BENCH_SLOWDOWN_MAX percent slower (default 5). OLD_DIR and NEW_DIR each
# hold one JSON file per process, the same number on both sides, taken in turn
# on one machine by the caller.
#
# One process is not a measurement. Other load on a shared host slows it for
# 100 ms and more at a time, the stack position it was given at exec moves the
# AES block rows by up to a quarter, and some hosts raise the clock for a run or
# two. So a side is judged by the upper quartile of its runs: above the runs the
# host slowed, which can be half of them and defeat a median, and below the rare
# boosted ones, which defeat a maximum.
#
# The speed compared is our own, MiB or operations a second, not the ratio to OpenSSL. Both sides run
# on the same machine within the same minute, so the ratio adds nothing but
# OpenSSL's own variation. It is still required: a row without one was
# not built and run as the floors (Tools/ci/bench-floor.sh) need it.
#
# There is one verdict and no rerun. A primitive missing from any new run, or
# a row without an OpenSSL ratio in any run, is a defect and fails whatever the
# speeds are.
#
# Given the two programs as well, it first asks whether they are the same file,
# byte for byte, as they are after a commit that touches tests only. A program
# is not slower than itself, so the speeds are then printed and not judged. A
# lost row or ratio fails all the same.
#
# Exit: 0 pass, 1 fail.
#
# Usage: Tools/ci/bench-compare.sh OLD_DIR NEW_DIR [OLD_PROGRAM NEW_PROGRAM]
set -euo pipefail

usage="usage: bench-compare.sh OLD_DIR NEW_DIR [OLD_PROGRAM NEW_PROGRAM]"
old_dir=${1:?$usage}
new_dir=${2:?$usage}
limit=${BENCH_SLOWDOWN_MAX:-5}
same_program=0
if [ "$#" -gt 2 ]; then
	old_program=${3:?$usage}
	new_program=${4:?$usage}
	for program in "$old_program" "$new_program"; do
		[ -s "$program" ] || {
			echo "error: $program is missing or empty" >&2
			exit 1
		}
	done
	if cmp -s "$old_program" "$new_program"; then
		same_program=1
	fi
fi

if ! command -v jq >/dev/null 2>&1; then
	echo "error: jq is required for the benchmark comparison." >&2
	exit 1
fi

shopt -s nullglob
old=("$old_dir"/*.json)
new=("$new_dir"/*.json)
if [ "${#old[@]}" -ne "${#new[@]}" ] || [ "${#old[@]}" -lt 5 ]; then
	echo "check-bench-slowdown: ${#old[@]} old and ${#new[@]} new runs; the upper quartile needs" >&2
	echo "check-bench-slowdown: the same number on both sides, at least 5." >&2
	exit 1
fi

# Every file becomes name -> row, then each primitive of either side one verdict.
verdicts=$(jq -n --argjson limit "$limit" --argjson runs "${#old[@]}" '
	def by_name($docs): $docs | map(reduce .results[] as $r ({}; .[$r.name] = $r));
	def upper_quartile($runs; $k):
	  $runs | map(.[$k] | .mib_per_second // .operations_per_second) | sort | .[(length - 1) * 3 / 4 | floor];
	by_name([inputs]) as $all
	| $all[:$runs] as $o
	| $all[$runs:] as $n
	| [ ($o + $n | map(keys_unsorted) | add | unique)[] as $k
	    | ($o | map(select(has($k)))) as $have
	    | if $n | all(has($k)) | not then {name: $k, kind: "missing"}
	      elif $have + $n | any((.[$k].ratio // 0) <= 0) then {name: $k, kind: "noref"}
	      elif $have | length == 0 then {name: $k, kind: "added"}
	      elif ($have | length) < ($o | length) then {name: $k, kind: "missing"}
	      else [upper_quartile($o; $k), upper_quartile($n; $k)] as [$before, $after]
	        | {name: $k, before: $before, after: $after, change: (($after / $before - 1) * 100),
	           kind: (if $after < $before * (100 - $limit) / 100 then "slow" else "ok" end)}
	      end ]' "${old[@]}" "${new[@]}")

# names KIND: the primitives with that verdict, one a line.
names() {
	jq -r --arg kind "$1" '.[] | select(.kind == $kind) | "  \(.name)"' <<<"$verdicts"
}

rc=0
missing=$(names missing)
if [ -n "$missing" ]; then
	echo "check-bench-slowdown: primitives missing from a run in $old_dir or $new_dir:" >&2
	printf '%s\n' "$missing" >&2
	rc=1
fi
noref=$(names noref)
if [ -n "$noref" ]; then
	echo "check-bench-slowdown: these primitives have no OpenSSL ratio in every run:" >&2
	printf '%s\n' "$noref" >&2
	echo "check-bench-slowdown: the bench must be built and run with OpenSSL (libssl-dev)." >&2
	rc=1
fi
[ "$rc" -eq 0 ] || exit "$rc"

echo "check-bench-slowdown: upper quartile of ${#old[@]} runs a side, MiB or operations a second:"
jq -r '.[] | if .kind == "added" then "  \(.name): new, not compared"
	else "  \(.name): \(.before) -> \(.after) (\(.change * 10 | round / 10)%)" end' <<<"$verdicts"

if [ "$same_program" -eq 1 ]; then
	echo "check-bench-slowdown: both sides ran the same program, byte for byte; nothing to judge"
	exit 0
fi

slow=$(names slow)
if [ -n "$slow" ]; then
	echo "check-bench-slowdown: more than $limit% slower:" >&2
	printf '%s\n' "$slow" >&2
	exit 1
fi
echo "check-bench-slowdown: none more than $limit% slower"
