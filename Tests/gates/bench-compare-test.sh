#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A gate that cannot fail proves nothing, so Tools/ci/bench-compare.sh is fed
# fixed JSON here: a row slower in every run must fail, identical code on a host
# that slows most runs must pass, one odd run must not decide in either
# direction, OpenSSL's own speed must not matter, and a lost row, a lost OpenSSL
# ratio, too few runs or a broken file must fail at once. The fixtures are
# written per run under build/, which is kept so a failed run can be read
# afterwards.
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

# side <name> <ecb MiB/s>...: one run per speed, next to a sha-256 row that
# never changes. A speed may carry its ratio as <speed>/<ratio>; "lost" drops
# the row from that run.
side() {
	local dir=$work/$1 run=10 speed ratio row
	shift
	mkdir "$dir"
	for speed in "$@"; do
		run=$((run + 1))
		ratio=1.5
		case $speed in
		*/*) ratio=${speed#*/} speed=${speed%/*} ;;
		esac
		row="{\"name\":\"aes-256-ecb blockwise\",\"ratio\":$ratio,\"mib_per_second\":$speed},"
		[ "$speed" != lost ] || row=''
		printf '{"schema":2,"results":[%s{"name":"sha-256","ratio":1.0,"mib_per_second":800}]}\n' \
			"$row" >"$dir/$run.json"
	done
}

expect() { # expect <wanted exit> <wanted text> <label> <old> <new> [<old program> <new program>]
	local want=$1 text=$2 label=$3 rc=0 out
	out=$(bash "$gate" "$work/$4" "$work/$5" "${@:6}" 2>&1) || rc=$?
	if [ "$rc" -eq "$want" ] && [[ $out == *"$text"* ]]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (exit $rc, wanted $want and \"$text\")" >&2
		printf '%s\n' "$out" >&2
	fi
}

side parent 1000 1000 1000 1000 1000
side same 1000 1000 1000 1000 1000
side limit 950 950 950 950 950
side slower 940 940 940 940 940
side busy 500 1000 480 1000 510
side slow-outlier 1000 1000 400 1000 1000
side fast-outlier 1000 1000 1300 1000 1000
side slower-fast-outlier 940 940 1300 940 940
side openssl-moves 1000/1.1 1000/1.1 1000/1.1 1000/1.1 1000/1.1
side lost-once 1000 1000 lost 1000 1000
side lost-all lost lost lost lost lost
side no-ratio-once 1000 1000 1000/0 1000 1000
side four 1000 1000 1000 1000
side broken 1000 1000 1000 1000 1000
printf '{"schema":2,"results":[' >"$work/broken/13.json"
mkdir "$work/empty"

slow="more than 5% slower:"
none="none more than 5% slower"
expect 0 "$none" "identical runs pass" parent same
expect 0 "$none" "a row exactly at the limit passes" parent limit
expect 1 "$slow" "a row 6% slower in every run fails" parent slower
expect 0 "$none" "identical code passes when the host slows most new runs" parent busy
expect 0 "$none" "one slow new run does not decide" parent slow-outlier
expect 0 "$none" "one fast parent run does not decide" fast-outlier same
expect 1 "$slow" "one fast new run does not hide a slowdown" parent slower-fast-outlier
expect 0 "$none" "a change on OpenSSL's side alone passes" parent openssl-moves
expect 1 "missing from a run" "a row one new run lost fails" parent lost-once
expect 1 "missing from a run" "a row every new run lost fails" parent lost-all
expect 0 "new, not compared" "a row the parent does not have passes" lost-all same
expect 1 "no OpenSSL ratio" "a new run without an OpenSSL ratio fails" parent no-ratio-once
expect 1 "no OpenSSL ratio" "a parent run without an OpenSSL ratio fails" no-ratio-once same
expect 1 "at least 5" "an unequal number of runs fails" parent four
expect 1 "at least 5" "four runs a side fail" four four
expect 1 "at least 5" "no runs at all fail" empty empty
printf 'one program' >"$work/program"
printf 'one program' >"$work/program-again"
printf 'two program' >"$work/program-other"
: >"$work/program-empty"
expect 0 "the same program" "a program is not slower than itself" parent slower \
	"$work/program" "$work/program-again"
expect 1 "$slow" "another program 6% slower fails" parent slower \
	"$work/program" "$work/program-other"
expect 1 "missing from a run" "a row the same program lost fails" parent lost-once \
	"$work/program" "$work/program-again"
expect 1 "no OpenSSL ratio" "the same program without an OpenSSL ratio fails" \
	parent no-ratio-once "$work/program" "$work/program-again"
expect 1 "missing or empty" "two empty programs are not the same program" parent slower \
	"$work/program-empty" "$work/program-empty"
expect 1 "missing or empty" "a program that is not there fails" parent same \
	"$work/program" "$work/program-lost"
rc=0
bash "$gate" "$work/parent" "$work/broken" >"$work/broken.txt" 2>&1 || rc=$?
if [ "$rc" -ne 0 ]; then
	passed=$((passed + 1))
	echo "ok: a file that is not JSON fails"
else
	failed=$((failed + 1))
	echo "FAIL: a file that is not JSON passed" >&2
fi

echo "bench-compare-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
