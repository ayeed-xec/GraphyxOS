#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A gate that cannot fail proves nothing, so Tools/ci/bench-floor.sh is fed
# fixed JSON here: rows at their floor must pass, a row below it once must ask
# for a second run (exit 2), the same row below it twice must fail, two
# different rows below it once each must pass, a floored row the result lost
# must fail at once, an arch with no floors must pass and a floor that is not
# a number must fail. The stored floors must be read for both architectures.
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

write_bench() { # write_bench <file> <gcm ratio> <sha ratio> [<drop>]
	local file=$1 gcm=$2 sha=$3 drop=${4:-}
	local rows=''
	[ "$drop" = "gcm" ] || rows="$rows{\"name\":\"aes-256-gcm encrypt\",\"ratio\":$gcm},"
	[ "$drop" = "sha" ] || rows="$rows{\"name\":\"sha-256\",\"ratio\":$sha},"
	printf '{"schema":2,"results":[%s]}\n' "${rows%,}" >"$file"
}

floors=$work/floors.txt
printf '# a comment\n\ntestarch 0.95 aes-256-gcm encrypt\ntestarch 0.90 sha-256\n' >"$floors"
broken=$work/broken.txt
printf 'testarch high sha-256\n' >"$broken"

write_bench "$work/at.json" 0.95 0.90
write_bench "$work/gcm-low.json" 0.94 1.00
write_bench "$work/sha-low.json" 1.00 0.89
write_bench "$work/lost.json" 1.00 1.00 sha

expect 0 "rows at their floor pass" "$floors" testarch "$work/at.json"
expect 2 "a row below its floor once asks for a second run" "$floors" testarch "$work/gcm-low.json"
expect 1 "a row below its floor twice fails" "$floors" testarch "$work/gcm-low.json" "$work/gcm-low.json"
expect 0 "a row that recovers in the second run passes" "$floors" testarch "$work/gcm-low.json" "$work/at.json"
expect 0 "two different rows below once each pass" "$floors" testarch "$work/gcm-low.json" "$work/sha-low.json"
expect 1 "a floored row missing from the result fails" "$floors" testarch "$work/lost.json"
expect 0 "an arch with no floors passes" "$floors" otherarch "$work/gcm-low.json"
expect 1 "a floor that is not a number fails" "$broken" testarch "$work/at.json"

for arch in x86_64 arm64; do
	printf '{"schema":2,"results":[]}\n' >"$work/empty.json"
	expect 1 "the stored $arch floors are read and miss an empty result" "$stored" "$arch" \
		"$work/empty.json"
done

echo "bench-floor-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
