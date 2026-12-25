#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/check-bti.sh must pass an arm64 Mach-O object whose global
# functions all start with a landing pad, fail one with a global function
# that starts without one (naming it), and leave out exempt names.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/check-bti-test.XXXXXX")
cc=(clang --target=arm64-graphyx-macosx14 -c -x assembler)

"${cc[@]}" -o "$work/good.o" - <<'S'
.text
.globl _guarded
_guarded:
	bti c
	ret
.globl _signed
_signed:
	pacibsp
	retab
_local_without_pad:
	ret
S
"${cc[@]}" -o "$work/bad.o" - <<'S'
.text
.globl _guarded
_guarded:
	bti c
	ret
.globl _unguarded
_unguarded:
	stp x29, x30, [sp, #-16]!
	ldp x29, x30, [sp], #16
	ret
S
printf '# test\n_unguarded   a vector, for the test\n' >"$work/exempt.txt"

pass=0 fail=0
check() {
	if "$@"; then pass=$((pass + 1)); else
		fail=$((fail + 1))
		echo "FAIL: $*" >&2
	fi
}
check Tools/ci/check-bti.sh "$work/good.o"
out=$(Tools/ci/check-bti.sh "$work/bad.o" 2>&1) && status=0 || status=$?
check test "$status" -eq 1
check grep -q '_unguarded: stp' <<<"$out"
check Tools/ci/check-bti.sh --exempt "$work/exempt.txt" "$work/bad.o"
echo "check-bti tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
