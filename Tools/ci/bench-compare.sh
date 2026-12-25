#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare libcc_kext bench JSON files and fail when a primitive got more than
# BENCH_SLOWDOWN_MAX percent slower (default 5) than OpenSSL, measured in each
# file's own process. Raw MiB/s is not compared: on a shared host it moves by
# ±15% between runs, while the ratio does not, so the same two files from one
# CI job stay meaningful.
#
# One comparison is not enough to call a regression: the same runner measures
# the same code up and down between runs. f6a35717fa changed only
# .github/workflows/corecrypto.yml, yet AES-256-GCM came out 8.7% slower in run
# 49511795471 and passed in run 49511803389. So a slowdown is a strike, not a
# verdict: the first comparison flags it (exit 2) and the caller reruns the
# benchmarks once in the opposite order for a second comparison. The gate fails
# only when the same primitive is slow in both, and both sets of numbers are
# printed either way. A primitive missing from the new file, or a row without
# an OpenSSL ratio, is a defect and still fails on the first comparison.
#
# A schema 1 file (written before the reference existed) has no ratio, so the
# first commit that records one cannot be judged against its parent; the gate
# says so once and starts judging at the next commit.
#
# Exit: 0 pass, 1 fail, 2 the first comparison flagged a slowdown and the
# caller should rerun the benchmarks and pass a second comparison.
#
# Usage: Tools/ci/bench-compare.sh OLD.json NEW.json [OLD2.json NEW2.json]
set -euo pipefail

old=${1:?usage: bench-compare.sh OLD.json NEW.json [OLD2.json NEW2.json]}
new=${2:?usage: bench-compare.sh OLD.json NEW.json [OLD2.json NEW2.json]}
old2=${3:-}
new2=${4:-}
if [ -n "$old2" ] && [ -z "$new2" ]; then
	echo "usage: bench-compare.sh OLD.json NEW.json [OLD2.json NEW2.json]" >&2
	exit 1
fi
limit=${BENCH_SLOWDOWN_MAX:-5}

if ! command -v jq >/dev/null 2>&1; then
	echo "error: jq is required for the benchmark comparison." >&2
	exit 1
fi

# audit OLD NEW TAG: judge one comparison, print its slow rows and leave the
# slow set in SLOW (a JSON array). Anything that is not a slowdown ends the
# script here with exit 1.
audit() {
	local old_file=$1 new_file=$2 tag=$3
	local new_schema old_schema issues missing noref slow_lines slow_count

	new_schema=$(jq -r '.schema // 1' "$new_file")
	if [ "$new_schema" -lt 2 ]; then
		echo "error: $new_file is schema $new_schema; the ratio gate needs schema 2." >&2
		exit 1
	fi
	ROWS=$(jq '.results | length' "$new_file")
	old_schema=$(jq -r '.schema // 1' "$old_file")
	if [ "$old_schema" -lt 2 ]; then
		echo "check-bench-slowdown: $old_file is schema $old_schema and records no OpenSSL ratio," >&2
		echo "check-bench-slowdown: so this commit is not judged; $ROWS primitives carry one" >&2
		echo "check-bench-slowdown: from here on." >&2
		SLOW='[]'
		return 0
	fi

	# Both files are read once and reduced to name -> ratio, so a missing
	# primitive, a row without a reference and a slow row are found in the
	# same pass.
	issues=$(jq -n --slurpfile old "$old_file" --slurpfile new "$new_file" --argjson limit "$limit" '
		def by_name($doc): reduce $doc.results[] as $r ({}; .[$r.name] = $r);
		def issues($o; $n; $limit):
		  [ $o | keys[] | . as $k
		    | if ($n | has($k) | not) then {name: $k, kind: "missing"}
		      elif ($o[$k].ratio <= 0 or $n[$k].ratio <= 0) then {name: $k, kind: "noref"}
		      elif (($n[$k].ratio / $o[$k].ratio * 100) < (100 - $limit)) then
		        {name: $k, kind: "slow", before: $o[$k].ratio, after: $n[$k].ratio,
		         mib_before: $o[$k].mib_per_second, mib_after: $n[$k].mib_per_second}
		      else empty end ];
		issues(by_name($old[0]); by_name($new[0]); $limit)')

	missing=$(printf '%s' "$issues" | jq -r '.[] | select(.kind == "missing") | .name')
	if [ -n "$missing" ]; then
		echo "check-bench-slowdown: primitives in $old_file are missing from $new_file:" >&2
		for name in $missing; do echo "  $name" >&2; done
		exit 1
	fi

	noref=$(printf '%s' "$issues" | jq -r '.[] | select(.kind == "noref") | .name')
	if [ -n "$noref" ]; then
		echo "check-bench-slowdown: these primitives have no OpenSSL ratio in both files:" >&2
		for name in $noref; do echo "  $name" >&2; done
		echo "check-bench-slowdown: the bench must be built and run with OpenSSL (libssl-dev)." >&2
		exit 1
	fi

	SLOW=$(printf '%s' "$issues" | jq -c '[.[] | select(.kind == "slow")]')
	slow_count=$(printf '%s' "$SLOW" | jq 'length')
	if [ "$slow_count" -gt 0 ]; then
		echo "check-bench-slowdown: $tag comparison, $slow_count of $ROWS primitives over $limit%:" >&2
		slow_lines=$(printf '%s' "$SLOW" | jq -r --argjson limit "$limit" \
			'.[] | "  \(.name) \(.before) -> \(.after) x OpenSSL (\(.mib_before) -> \(.mib_after) MiB/s)"')
		printf '%s\n' "$slow_lines" >&2
	fi
}

audit "$old" "$new" first
first_slow=$SLOW
first_count=$(printf '%s' "$first_slow" | jq 'length')

if [ "$first_count" -eq 0 ]; then
	echo "check-bench-slowdown: $ROWS primitives, none more than $limit% slower than OpenSSL"
	exit 0
fi

if [ -z "$old2" ]; then
	echo "check-bench-slowdown: this is a strike, not a verdict: rerun both benchmarks in" >&2
	echo "check-bench-slowdown: the opposite order and pass the second comparison." >&2
	exit 2
fi

audit "$old2" "$new2" second
second_slow=$SLOW

same=$(jq -n --argjson a "$first_slow" --argjson b "$second_slow" --argjson limit "$limit" '
	($b | map(.name)) as $names
	| [ $a[] | select(.name as $n | $names | index($n)) ]
	| .[] | "check-bench-slowdown: \(.name) is over \($limit)% slower in both comparisons"')

if [ -n "$same" ]; then
	printf '%s\n' "$same" >&2
	count=$(printf '%s\n' "$same" | grep -c .)
	echo "check-bench-slowdown: $count of $ROWS primitives regressed in both comparisons" >&2
	exit 1
fi

if [ "$(printf '%s' "$second_slow" | jq 'length')" -eq 0 ]; then
	echo "check-bench-slowdown: $ROWS primitives, none more than $limit% slower than OpenSSL;" >&2
	echo "check-bench-slowdown: the first comparison's flags did not repeat" >&2
	exit 0
fi

echo "check-bench-slowdown: $first_count of $ROWS primitives were flagged once and not in" >&2
echo "check-bench-slowdown: the same set twice; no primitive is over $limit% slower in both" >&2
