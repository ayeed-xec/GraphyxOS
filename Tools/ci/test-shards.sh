#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Which shard of `forge test` runs which test (ADR-871, ADR-874). Sourced by
# Tools/ci/gates.sh, and run by hand to see a split:
#
#   Tools/ci/test-shards.sh <count> <name>...     prints `<shard> <seconds> <name>` a test
#
# test_shards COUNT NAME...: sets shard_of[NAME] to the shard of each name, from
# 0 to COUNT-1. The names are taken heaviest first by Tools/ci/test-weights.txt
# (30 seconds without a line), equal ones by name, and each goes to the shard that
# is lightest so far, the lowest of equals. Every name gets one shard, whatever
# the weights say, so the shards together are the list and no two share a test;
# the order the names are given in does not change the split. TEST_WEIGHTS names
# another file of weights, for tests.
test_shards() {
	local count=$1 name seconds line shard lightest i
	local -A weight=()
	local -a load=() order=()
	local file=${TEST_WEIGHTS:-$(dirname "${BASH_SOURCE[0]}")/test-weights.txt}
	shift
	declare -gA shard_of=()
	declare -gA weight_of=()
	[[ $count =~ ^[1-9][0-9]*$ ]] || {
		echo "error: test_shards: '$count' is not a number of shards" >&2
		return 1
	}
	if [ -r "$file" ]; then
		while read -r name seconds _; do
			[[ $name != '#'* && $seconds =~ ^[0-9]+$ ]] || continue
			weight[$name]=$seconds
		done <"$file"
	fi
	for ((i = 0; i < count; i++)); do
		load[i]=0
	done
	# Zero-padded seconds first, so that a plain sort of the lines is by weight.
	mapfile -t order < <(for name in "$@"; do
		printf '%09d %s\n' "${weight[$name]:-30}" "$name"
	done | LC_ALL=C sort -u -k1,1r -k2,2)
	for line in "${order[@]}"; do
		seconds=$((10#${line%% *}))
		name=${line#* }
		lightest=0
		for ((i = 1; i < count; i++)); do
			if [ "${load[i]}" -lt "${load[lightest]}" ]; then
				lightest=$i
			fi
		done
		shard=$lightest
		shard_of[$name]=$shard
		weight_of[$name]=$seconds
		load[shard]=$((load[shard] + seconds))
	done
}

if [ "${BASH_SOURCE[0]}" = "$0" ]; then
	set -euo pipefail
	[ "$#" -ge 2 ] || {
		echo "usage: test-shards.sh <count> <name>..." >&2
		exit 2
	}
	test_shards "$@"
	shift
	for name in "$@"; do
		printf '%s %s %s\n' "${shard_of[$name]}" "${weight_of[$name]}" "$name"
	done | LC_ALL=C sort -n -k1,1 -k3,3
fi
