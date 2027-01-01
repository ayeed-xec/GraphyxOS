#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Hold each libcc_kext primitive to a stored floor for its speed relative to
# OpenSSL. Tools/ci/bench-compare.sh only looks at the last accepted commit
# (Tools/ci/bench-baseline.sh), so a primitive can lose 4% a commit for ever
# and never trip it; this gate compares the same ratio with a number kept in
# the tree.
#
# FLOORS is text, one row a line: architecture, floor, then the bench row's
# name to the end of the line; blank lines and lines starting with # are
# skipped. RESULT_DIR holds one JSON file per process. A row is judged by the
# median of its ratios, so one odd process never decides; there is one verdict
# and no rerun. A floored row missing from any run, or without an OpenSSL ratio
# in any run, fails whatever the others say, and so does a line of FLOORS that
# cannot be read. An arch with no floors passes and says so.
#
# Exit: 0 pass, 1 fail.
#
# Usage: Tools/ci/bench-floor.sh FLOORS ARCH RESULT_DIR
set -euo pipefail

usage="usage: bench-floor.sh FLOORS ARCH RESULT_DIR"
floors=${1:?$usage}
arch=${2:?$usage}
result_dir=${3:?$usage}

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

shopt -s nullglob
runs=("$result_dir"/*.json)
if [ "${#runs[@]}" -lt 3 ]; then
	echo "check-bench-floor: ${#runs[@]} runs in $result_dir; a median needs at least 3" >&2
	exit 1
fi

issues=$(jq -n --argjson floors "$wanted" '
	def median: sort | length as $n | (.[($n - 1) / 2 | floor] + .[$n / 2 | floor]) / 2;
	([inputs] | map(reduce .results[] as $r ({}; .[$r.name] = $r.ratio))) as $have
	| [ $floors | to_entries[] | .key as $k | .value as $floor
	    | ($have | map(.[$k] // 0)) as $ratios
	    | if $ratios | any(. <= 0) then {name: $k, kind: "missing"}
	      elif ($ratios | median) < $floor then
	        {name: $k, kind: "low", ratio: ($ratios | median), floor: $floor}
	      else empty end ]' "${runs[@]}")

missing=$(jq -r '.[] | select(.kind == "missing") | "  \(.name)"' <<<"$issues")
if [ -n "$missing" ]; then
	echo "check-bench-floor: floored primitives with no OpenSSL ratio in every run:" >&2
	printf '%s\n' "$missing" >&2
	exit 1
fi
low=$(jq -r '.[] | "  \(.name): \(.ratio) x OpenSSL, floor \(.floor)"' <<<"$issues")
if [ -n "$low" ]; then
	echo "check-bench-floor: below the floor, median of ${#runs[@]} runs:" >&2
	printf '%s\n' "$low" >&2
	exit 1
fi
echo "check-bench-floor: $count primitives on $arch, none below its floor (median of ${#runs[@]} runs)"
