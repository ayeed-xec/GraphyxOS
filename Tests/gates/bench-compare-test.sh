#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A gate that cannot fail proves nothing, so Tools/ci/bench-compare.sh is fed
# fixed JSON here: a row slow in the first comparison alone must pass, the same
# row slow in both must fail, two different rows slow once each must pass, a
# row the new file lost must fail at once, and a single flagged comparison must
# ask for the second (exit 2). The fixtures are written per run under build/,
# which is kept so a failed run can be read afterwards.
#
#   bash Tests/gates/bench-compare-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/bench-compare-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
gate=$root/Tools/ci/bench-compare.sh

passed=0
failed=0

ok() {
	passed=$((passed + 1))
	echo "ok: $1"
}

bad() {
	failed=$((failed + 1))
	echo "FAIL: $1" >&2
}

# row <name> <ratio>: one bench row, enough of it for the gate to judge.
# MiB/s is carried because the gate prints it with the ratio.
write_bench() { # write_bench <file> <gcm ratio> <ecb ratio> <sha ratio> [<drop>]
	local file=$1 gcm=$2 ecb=$3 sha=$4 drop=${5:-}
	local rows=''
	[ "$drop" = "gcm" ] || rows="$rows{\"name\":\"aes-256-gcm encrypt\",\"ratio\":$gcm,\"mib_per_second\":9000},"
	[ "$drop" = "ecb" ] || rows="$rows{\"name\":\"aes-256-ecb blockwise\",\"ratio\":$ecb,\"mib_per_second\":1000},"
	[ "$drop" = "sha" ] || rows="$rows{\"name\":\"sha-256\",\"ratio\":$sha,\"mib_per_second\":800},"
	printf '{"schema":2,"results":[%s]}\n' "${rows%,}" >"$file"
}

parent=$work/parent.json
clean=$work/head-clean.json
slow_once=$work/head-slow-once.json
slow_same=$work/head-slow-same.json
slow_other=$work/head-slow-other.json
missing=$work/head-missing.json

write_bench "$parent" 1.0 1.0 1.0
write_bench "$clean" 1.0 1.0 1.0
# 0.90 against 1.0 is 10% slower, over the 5% limit.
write_bench "$slow_once" 0.90 1.0 1.0
write_bench "$slow_same" 0.90 1.0 1.0
write_bench "$slow_other" 1.0 0.90 1.0
write_bench "$missing" 1.0 1.0 1.0 sha

out=''

# case <name> <wanted exit> <args...>: run the gate and compare its status.
case_() {
	local name=$1 want=$2
	shift 2
	local rc=0
	out=$("$gate" "$@" 2>&1) || rc=$?
	if [ "$rc" -eq "$want" ]; then
		ok "$name"
	else
		bad "$name (exit $rc, wanted $want)"
		printf '%s\n' "$out" >&2
	fi
}

case_ "a clean comparison passes" 0 "$parent" "$clean"
case_ "one flagged comparison asks for the second" 2 "$parent" "$slow_once"
case_ "a slowdown in the first comparison alone passes" 0 "$parent" "$slow_once" "$parent" "$clean"
case_ "the same row slow in both comparisons fails" 1 "$parent" "$slow_once" "$parent" "$slow_same"
# Both sets of numbers are printed whatever the verdict.
if printf '%s' "$out" | grep -q 'first comparison' &&
	printf '%s' "$out" | grep -q 'second comparison' &&
	printf '%s' "$out" | grep -q 'is over 5% slower in both comparisons'; then
	ok "both comparisons' numbers and the repeated row are printed"
else
	bad "both comparisons' numbers and the repeated row are printed"
	printf '%s\n' "$out" >&2
fi
case_ "different rows slow once each pass" 0 "$parent" "$slow_once" "$parent" "$slow_other"
case_ "a row the new file lost fails at once" 1 "$parent" "$missing"

echo "bench-compare: $passed passed, $failed failed"
[ "$failed" -eq 0 ] || exit 1
