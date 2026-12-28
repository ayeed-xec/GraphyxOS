#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A gate that cannot fail proves nothing, so Tools/ci/bench-floor.sh is fed
# fixed JSON here: rows at their floor must pass, a row whose median is below it
# must fail, one odd run must not decide in either direction, a floored row lost
# from one run or without an OpenSSL ratio must fail at once, too few runs must
# fail, an arch with no floors must pass and a floor that is not a number must
# fail. The stored floors must be read for both architectures.
#
#   bash Tests/gates/bench-floor-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/bench-floor-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
gate=$root/Tools/ci/bench-floor.sh
stored=$root/Tests/host/libcc_kext_bench/floors.txt

passed=0
failed=0

expect() { # expect <want exit> <label> <gate args...>
	local want=$1 label=$2 rc=0
	shift 2
	bash "$gate" "$@" >"$work/out.txt" 2>&1 || rc=$?
	if [ "$rc" -eq "$want" ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (exit $rc, wanted $want)" >&2
		cat "$work/out.txt" >&2
	fi
}

# result <name> <gcm ratio>...: one run per ratio, next to a sha-256 row at its
# floor; "lost" drops the gcm row from that run.
result() {
	local dir=$work/$1 run=10 ratio row
	shift
	mkdir "$dir"
	for ratio in "$@"; do
		run=$((run + 1))
		row="{\"name\":\"aes-256-gcm encrypt\",\"ratio\":$ratio},"
		[ "$ratio" != lost ] || row=''
		printf '{"schema":2,"results":[%s{"name":"sha-256","ratio":0.90}]}\n' "$row" >"$dir/$run.json"
	done
}

floors=$work/floors.txt
printf '# a comment\n\ntestarch 0.95 aes-256-gcm encrypt\ntestarch 0.90 sha-256\n' >"$floors"
broken=$work/broken.txt
printf 'testarch high sha-256\n' >"$broken"

result at 0.95 0.95 0.95
result low 0.94 0.94 0.94
result low-once 0.95 0.40 0.95
result high-once 0.94 2.00 0.94
result lost-once 0.95 lost 0.95
result no-ratio-once 0.95 0 0.95
result two 0.95 0.95

expect 0 "rows at their floor pass" "$floors" testarch "$work/at"
expect 1 "a row below its floor fails" "$floors" testarch "$work/low"
expect 0 "one low run does not decide" "$floors" testarch "$work/low-once"
expect 1 "one high run does not hide a low row" "$floors" testarch "$work/high-once"
expect 1 "a floored row one run lost fails" "$floors" testarch "$work/lost-once"
expect 1 "a run without an OpenSSL ratio fails" "$floors" testarch "$work/no-ratio-once"
expect 1 "two runs fail" "$floors" testarch "$work/two"
expect 0 "an arch with no floors passes" "$floors" otherarch "$work/low"
expect 1 "a floor that is not a number fails" "$broken" testarch "$work/at"

mkdir "$work/empty"
for run in 11 12 13; do printf '{"schema":2,"results":[]}\n' >"$work/empty/$run.json"; done
for arch in x86_64 arm64; do
	expect 1 "the stored $arch floors are read and miss an empty result" "$stored" "$arch" \
		"$work/empty"
done

echo "bench-floor-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
