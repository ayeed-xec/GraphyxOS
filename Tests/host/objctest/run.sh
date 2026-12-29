#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/objctest, which compiles Apple's tests of the Objective-C runtime (ADR-271): the
# configurations that a test gets, the reasons it gives for those it does not, what goes
# on the volume, and the lists that it refuses. The tests here build with cp, so the run
# needs neither the compiler nor an SDK.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/objctest.XXXXXX")}
mkdir -p "$dir"
work=$(mktemp -d "$dir/run.XXXXXX")

passed=0
failed=0
ok() { passed=$((passed + 1)); }
bad() {
	echo "FAIL: $1" >&2
	failed=$((failed + 1))
}
has_line() {
	if grep -qE -- "$2" "$3"; then ok; else bad "$1: no line '$2' in $3"; fi
}
is_file() {
	if [[ -f "$2" ]]; then ok; else bad "$1: no $2"; fi
}
compile() {
	local arch=$1 known=$2 out=$3
	shift 3
	"$work/objctest" --arch "$arch" --tests "$here/tests" --sdk "$work" --known "$known" \
		--include "$here" --out "$out" "$@" >"$out.txt" 2>&1
}

bash "$root/Tools/objctest/build.sh" --out "$work/objctest"
tab=$'\t'
printf '%s\n' '# a comment' 'broken all fails it is broken' 'intel arm64 fails it is for x86_64' >"$work/known"

if compile x86_64 "$work/known" "$work/x86_64"; then ok; else bad "the tests for x86_64"; fi
on=$work/x86_64/root/objc4
has_line "a test without a memory model runs with ARC" "^run${tab}both${tab}arc-objc${tab}.*NAME=value" "$on/list"
has_line "a test for MRC runs without ARC" "^run${tab}manual${tab}mrc-objc${tab}" "$on/list"
has_line "a list of languages gives each of them" "^run${tab}manual${tab}mrc-objc\\+\\+${tab}" "$on/list"
has_line "the other configurations say why not" "^skip${tab}manual${tab}arc-objc${tab}MEM is arc, the test is for mrc" "$on/list"
has_line "a command that fails is a failure" "^fail${tab}broken${tab}arc-objc${tab}it does not build: " "$on/list"
has_line "a test for this architecture runs" "^run${tab}intel${tab}arc-objc${tab}" "$on/list"
is_file "the program goes on the volume" "$on/arc-objc/both.build/both.exe"
is_file "and what it has to write" "$on/arc-objc/both.build/expected-output"
has_line "the known failures go with it" "^broken${tab}fails${tab}it is broken$" "$on/known"
if grep -q '^intel' "$on/known"; then bad "a line for arm64 is on x86_64's list"; else ok; fi

if compile arm64 "$work/known" "$work/arm64" intel; then ok; else bad "one test for arm64"; fi
on=$work/arm64/root/objc4
has_line "a test for the other architecture does not" "^skip${tab}intel${tab}arc-objc${tab}ARCH is arm64, the test is for x86_64" "$on/list"
has_line "its line of the known failures is there" "^intel${tab}" "$on/known"
if grep -q "^broken" "$on/known"; then bad "a known failure that was not asked for"; else ok; fi
if grep -q "${tab}both${tab}" "$on/list"; then bad "a test that was not asked for is there"; else ok; fi

echo 'broken all fails' >"$work/no-reason"
if compile x86_64 "$work/no-reason" "$work/refused"; then bad "a failure without a reason"; else ok; fi
if compile riscv64 "$work/known" "$work/riscv64"; then bad "an unknown architecture"; else ok; fi

echo "objctest: $passed passed, $failed failed"
[[ $failed -eq 0 ]]
