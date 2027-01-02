#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/test-shards.sh decides which job runs a test, so a fault in it could
# leave a test in no job. For one to nine shards, and for weights that are
# there, absent, equal or not numbers, the shards must hold every name once
# and only the names given; the order of the names must not change the split;
# and the heavy tests must not pile up in one shard.
#
#   bash Tests/gates/test-shards-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/test-shards-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
# shellcheck disable=SC1091
. "$root/Tools/ci/test-shards.sh"

passed=0
failed=0
ok() {
	passed=$((passed + 1))
	echo "ok: $*"
}
bad() {
	failed=$((failed + 1))
	echo "FAIL: $*" >&2
}

cat >"$work/weights" <<'WEIGHTS'
# a comment
heavy 700
big-a 300
big-b 300
big-c 300
mid 120
odd not-a-number
gone 999
WEIGHTS
names=(heavy big-a big-b big-c mid odd small-a small-b small-c small-d small-e "dash-name" under_score)

# whole COUNT NAME...: every name has one shard below COUNT, and no other name has one.
whole() {
	local count=$1 name
	shift
	[ "${#shard_of[@]}" -eq "$#" ] || return 1
	for name in "$@"; do
		[[ ${shard_of[$name]:-} =~ ^[0-9]+$ ]] || return 1
		[ "${shard_of[$name]}" -lt "$count" ] || return 1
	done
}

for weights in "$work/weights" "$work/absent"; do
	for count in 1 2 3 4 5 6 7 8 9; do
		if TEST_WEIGHTS=$weights test_shards "$count" "${names[@]}" && whole "$count" "${names[@]}"; then
			ok "$count shards of ${weights##*/}: every name once"
		else
			bad "$count shards of ${weights##*/}: a name has no shard, or a wrong one"
		fi
	done
done

TEST_WEIGHTS=$work/weights test_shards 4 "${names[@]}"
first=$(for name in "${names[@]}"; do echo "$name ${shard_of[$name]}"; done | LC_ALL=C sort)
reversed=()
for ((i = ${#names[@]} - 1; i >= 0; i--)); do
	reversed+=("${names[i]}")
done
TEST_WEIGHTS=$work/weights test_shards 4 "${reversed[@]}"
second=$(for name in "${names[@]}"; do echo "$name ${shard_of[$name]}"; done | LC_ALL=C sort)
if [ "$first" = "$second" ]; then
	ok "the order of the names does not change the split"
else
	bad "the split follows the order of the names"
fi

TEST_WEIGHTS=$work/weights test_shards 4 "${names[@]}"
if [ "${shard_of[heavy]}" != "${shard_of[big-a]}" ] && [ "${shard_of[big-a]}" != "${shard_of[big-b]}" ] &&
	[ "${shard_of[big-b]}" != "${shard_of[big-c]}" ] && [ "${shard_of[heavy]}" != "${shard_of[big-c]}" ] &&
	[ "${shard_of[heavy]}" != "${shard_of[big-b]}" ] && [ "${shard_of[big-a]}" != "${shard_of[big-c]}" ]; then
	ok "the four heaviest tests are in four shards"
else
	bad "heavy tests share a shard while another has none"
fi
if [ -z "${shard_of[gone]:-}" ]; then
	ok "a weight without a test gives no test"
else
	bad "a line of the weights made a test"
fi

if test_shards 0 "${names[@]}" 2>/dev/null; then
	bad "0 shards were accepted"
else
	ok "0 shards are refused"
fi

echo "test-shards-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
