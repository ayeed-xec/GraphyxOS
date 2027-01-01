#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The quality gate: one score, over the criteria DESIGN.md 2.7 names, each one
# measured here rather than asserted, and a pass only when every row but one
# passes. Rows 1-4 are quality, rows 5-6 performance; the performance rows
# compare the numbers measured now against Tools/ci/quality-baseline.txt and fail
# a regression over 5 %, the tolerance 11-quality.md sets.
#
# The UI-runtime rows this gate used to score measured the C AppKit prototype,
# which is archived and not built (ADR-52); they return with the Objective-C
# AppKit in Wave 2.
#
#   bash Tools/ci/check-quality.sh            # score, exit 1 below the pass mark
#   bash Tools/ci/check-quality.sh --record   # re-measure the baseline
#
# It reads timings with bash's own `time`, and never runs sed or awk, because
# Tools/ci/check-host-tools.sh scans this file as a build script.

set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

baseline=Tools/ci/quality-baseline.txt
record=0
[ "${1:-}" = "--record" ] && record=1

compile_budget_ms=1000
budget_5pct=5
# A percentage-only tolerance is flaky on small numbers: 5 % of a 58 ms compile
# is 3 ms, less than scheduler noise. Time rows also get this absolute slack.
timing_floor_ms=15

tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

cc=${CC:-clang}
cflags=(-std=c11 -O1 -g -Wall -Wextra -Werror)
includes=(-I"$root/Manifests/libSystem/include"
	-I"$root/Manifests/CoreFoundation/include"
	-I"$root/Docs/design/archive/c-prototype/CoreGraphics-include"
	-I"$root/Frameworks/CoreText/include"
	-isystem "$("$cc" -print-resource-dir)/include")
sysinc=("${includes[@]}" -nostdinc)

score=0
rows_total=0
report=''

# row <ok 0|1> <points> <row> <detail>
row() {
	rows_total=$((rows_total + 1))
	if [ "$1" -eq 1 ]; then
		score=$((score + $2))
		report="${report}ok   $2  $3 — $4
"
	else
		report="${report}FAIL $2  $3 — $4
"
	fi
}
pass() { row 1 "$1" "$2" "$3"; }
failg() { row 0 "$1" "$2" "$3"; }

# run_gate <points> <row> <command...>: the row's points if the gate exits 0.
run_gate() {
	local points=$1 name=$2 out rc
	shift 2
	if out=$("$@" 2>&1); then
		pass "$points" "$name" 'exit 0'
	else
		rc=$?
		failg "$points" "$name" "exit $rc: $(printf '%s' "$out" | head -n 2 | tr '\n' ' ')"
	fi
}

# elapsed_ms <command...>: wall milliseconds, from bash's `time` at 1 ms.
TIMEFORMAT='%3R'
elapsed_ms() {
	local t whole frac
	t=$( { time "$@" >/dev/null 2>&1; } 2>&1 )
	whole=${t%.*}
	frac=${t#*.}
	[ "$frac" = "$t" ] && frac=0
	while [ "${#frac}" -lt 3 ]; do
		frac="${frac}0"
	done
	printf '%s\n' $((whole * 1000 + 1$frac - 1000))
}

# within <measured> <baseline>: 0 when measured is not more than 5 % plus the
# timing floor over it.
within() {
	local limit
	limit=$(($2 + $2 * budget_5pct / 100 + timing_floor_ms))
	[ "$1" -le "$limit" ]
}

# ---- the gates that already exist -----------------------------------------

run_gate 1 'format gate' Tools/ci/check-format.sh
run_gate 1 'licence gates (SPDX + crates)' bash -c 'Tools/ci/check-crate-licenses.sh && Tools/ci/check-spdx.sh'
run_gate 1 'host-tool gate (no GPL program)' Tools/ci/check-host-tools.sh
run_gate 1 'architecture gate (arm64, x86_64, riscv64)' Tools/ci/check-arch.sh --require-riscv64

# ---- the performance rows -------------------------------------------------

p95=0
count=0
mkdir -p "$tmp/obj"
for src in Frameworks/*/src/*.c; do
	# The best of three runs: a single wall-clock sample carries scheduler
	# noise, and the minimum is the stable one. Two samples is not enough:
	# the row is a maximum over the file set, so the one file that sets it
	# is the one measured worst by noise (225 ms against 201 ms recorded).
	best=
	for _ in 1 2 3; do
		t=$(elapsed_ms "$cc" "${cflags[@]}" "${sysinc[@]}" -c "$src" -o "$tmp/obj/$(basename "${src%.c}").o")
		if [ -z "$best" ] || [ "$t" -lt "$best" ]; then
			best=$t
		fi
	done
	printf '%s\n' "$best" >>"$tmp/compile.txt"
	count=$((count + 1))
done
if [ "$count" -gt 0 ]; then
	sort -n "$tmp/compile.txt" -o "$tmp/compile.txt"
	seen=0
	while IFS= read -r line; do
		seen=$((seen + 1))
		if [ "$seen" -ge $(((count * 95 + 99) / 100)) ]; then
			p95=$line
			break
		fi
	done <"$tmp/compile.txt"
fi
if [ "$count" -gt 0 ] && [ "$p95" -le "$compile_budget_ms" ]; then
	pass 1 'P10: per-file compile p95' "$p95 ms over $count files, budget $compile_budget_ms ms"
else
	failg 1 'P10: per-file compile p95' "$p95 ms over $count files, budget $compile_budget_ms ms, over budget"
fi

# ---- the baseline ---------------------------------------------------------

b_p95=''
if [ -r "$baseline" ]; then
	while IFS= read -r line; do
		case $line in
		compile_p95_ms=*) b_p95=${line#compile_p95_ms=} ;;
		esac
	done <"$baseline"
fi

if [ "$record" -eq 1 ]; then
	cat >"$baseline" <<EOF
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The numbers Tools/ci/check-quality.sh measures and enforces. A row fails when
# a run measures more than 5 % over these, or over the budget beside it (the
# P10 compile budget in 11-quality.md). Re-record with:
#
#   bash Tools/ci/check-quality.sh --record
#
# Measured $(date -u +%Y-%m-%dT%H:%MZ) on $(uname -sm), $("$cc" --version | head -n 1).
compile_p95_ms=$p95
EOF
	printf 'recorded %s: compile p95 %s ms\n' "$baseline" "$p95"
	exit 0
fi

if [ -n "$b_p95" ] && within "$p95" "$b_p95"; then
	pass 1 'compile p95 against the baseline' "$p95 ms, baseline $b_p95 ms, 5 % allowed"
else
	failg 1 'compile p95 against the baseline' "$p95 ms, baseline ${b_p95:-missing}"
fi

# ---- the score ------------------------------------------------------------

pass_mark=$((rows_total - 1))
printf '\nquality gate: quality and performance\n\n'
printf '%s' "$report"
printf '\nscore: %d/%d (pass at %d)\n' "$score" "$rows_total" "$pass_mark"
if [ "$score" -ge "$pass_mark" ]; then
	echo 'quality gate: OK'
	exit 0
fi
echo 'quality gate: FAILED'
exit 1
