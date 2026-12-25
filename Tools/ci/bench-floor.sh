#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Hold each libcc_kext primitive to a stored floor for its speed relative to
# OpenSSL. Tools/ci/bench-compare.sh only looks at the parent commit, so a
# primitive can lose 4% a commit for ever and never trip it; this gate compares
# the same ratio with a number kept in the tree.
#
# FLOORS is text, one row a line: architecture, floor, then the bench row's
# name to the end of the line; blank lines and lines starting with # are
# skipped. A row of the result that is below its floor is a strike (exit 2),
# because one run on a shared host can be slow for no reason of ours; the
# caller reruns the benchmark and passes the second result, and the gate fails
# only for a row below its floor in both. A floored row missing from the
# result, or one with no OpenSSL ratio, fails at once, and so does a line of
# FLOORS that cannot be read. An arch with no floors passes and says so.
#
# Exit: 0 pass, 1 fail, 2 rerun the benchmark and pass a second result.
#
# Usage: Tools/ci/bench-floor.sh FLOORS ARCH RESULT.json [RESULT2.json]
set -euo pipefail

usage="usage: bench-floor.sh FLOORS ARCH RESULT.json [RESULT2.json]"
floors=${1:?$usage}
arch=${2:?$usage}
result=${3:?$usage}
result2=${4:-}

if ! command -v jq >/dev/null 2>&1; then
	echo "error: jq is required for the benchmark floor." >&2
	exit 1
fi

# The floors for this arch as one JSON object, name -> floor.
wanted='{}'
count=0
while IFS=' ' read -r row_arch row_floor row_name || [ -n "$row_arch" ]; do
	case $row_arch in
	'' | '#'*) continue ;;
	esac
	if [ -z "$row_name" ] || ! [[ $row_floor =~ ^[0-9]+\.[0-9]+$ ]]; then
		echo "check-bench-floor: $floors: cannot read \"$row_arch $row_floor $row_name\"" >&2
		exit 1
	fi
	[ "$row_arch" = "$arch" ] || continue
	wanted=$(jq -c --arg name "$row_name" --argjson floor "$row_floor" '.[$name] = $floor' <<<"$wanted")
	count=$((count + 1))
done <"$floors"

if [ "$count" -eq 0 ]; then
	echo "check-bench-floor: no floors stored for $arch; nothing is judged"
	exit 0
fi

# audit RESULT: leave the rows below their floor in LOW (a JSON array) and
# print them. A floored row without a ratio ends the script with exit 1.
audit() {
	local file=$1 issues missing
	issues=$(jq -n --argjson floors "$wanted" --slurpfile result "$file" '
		(reduce $result[0].results[] as $r ({}; .[$r.name] = $r.ratio)) as $have
		| [ $floors | to_entries[] | .key as $k | .value as $floor
		    | if ($have | has($k) | not) or ($have[$k] <= 0) then {name: $k, kind: "missing"}
		      elif $have[$k] < $floor then {name: $k, kind: "low", ratio: $have[$k], floor: $floor}
		      else empty end ]')
	missing=$(printf '%s' "$issues" | jq -r '.[] | select(.kind == "missing") | "  \(.name)"')
	if [ -n "$missing" ]; then
		echo "check-bench-floor: floored primitives with no OpenSSL ratio in $file:" >&2
		printf '%s\n' "$missing" >&2
		exit 1
	fi
	LOW=$(printf '%s' "$issues" | jq -c '[.[] | select(.kind == "low")]')
	printf '%s' "$LOW" | jq -r '.[] | "  \(.name): \(.ratio) x OpenSSL, floor \(.floor)"' >&2
}

audit "$result"
first=$LOW
if [ "$(printf '%s' "$first" | jq 'length')" -eq 0 ]; then
	echo "check-bench-floor: $count primitives on $arch, none below its floor"
	exit 0
fi
if [ -z "$result2" ]; then
	echo "check-bench-floor: this is a strike, not a verdict: rerun the benchmark and" >&2
	echo "check-bench-floor: pass the second result." >&2
	exit 2
fi

audit "$result2"
both=$(jq -n -r --argjson a "$first" --argjson b "$LOW" '
	($b | map(.name)) as $names | $a[] | select(.name as $n | $names | index($n))
	| "check-bench-floor: below its floor in both runs: \(.name)"')
if [ -n "$both" ]; then
	printf '%s\n' "$both" >&2
	exit 1
fi
echo "check-bench-floor: $count primitives on $arch; the rows below the floor did not repeat"
