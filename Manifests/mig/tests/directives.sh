#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The # lines migcom reads after cpp, as lexxer.l treats them: a line marker
# sets the line number, #pragma is skipped without touching it, and any other
# # line is "illegal # directive". Each fixture in Tests/fixtures/mig/directives
# must fail with the one error line expected for it here.
#
# usage: directives.sh [--work <dir>] [path/to/mig]
#
#   --work <dir>  a new or empty directory for the test's files (default: a new
#                 build/mig-directives.* in the tree); it is left for
#                 inspection, since nothing here deletes files (AGENTS.md)
#   path/to/mig   default: the stage-1 mig
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
FIXTURES=$ROOT/Tests/fixtures/mig/directives
WORK=""
if [ "${1-}" = --work ]; then
	[ "$#" -ge 2 ] || {
		echo "error: --work needs a directory" >&2
		exit 2
	}
	WORK=$2
	shift 2
fi
MIG=${1:-$("$ROOT/Tools/toolchain/buildtools.sh" --print-bin)/mig}

[ -x "$MIG" ] || {
	echo "error: $MIG is not built; run 'forge bootstrap' or Tools/toolchain/buildtools.sh" >&2
	exit 1
}
# the fixtures are run from another directory, so the path must be absolute
MIG=$(cd "$(dirname "$MIG")" && pwd)/$(basename "$MIG")

if [ -z "$WORK" ]; then
	mkdir -p "$ROOT/build"
	WORK=$(mktemp -d "$ROOT/build/mig-directives.XXXXXX")
elif [ -n "$(ls -A "$WORK" 2>/dev/null)" ]; then
	echo "error: $WORK is not empty; give --work a new directory" >&2
	exit 1
fi
mkdir -p "$WORK"
# the fixtures are generated from inside the fixture directory, so a relative
# --work would land there instead: make it absolute before anything uses it
WORK=$(cd "$WORK" && pwd)

failed=0
# expect <fixture> <error line mig must print>
expect() {
	local name=$1 line=$2
	if (cd "$FIXTURES" && "$MIG" -header "$WORK/$name.h" -user "$WORK/${name}User.c" \
		-server "$WORK/${name}Server.c" "$name.defs") 2>"$WORK/$name.stderr"; then
		echo "FAIL: mig accepted $name.defs" >&2
		failed=$((failed + 1))
	elif ! grep -qxF -- "$line" "$WORK/$name.stderr"; then
		cat "$WORK/$name.stderr" >&2
		echo "FAIL: $name.defs: expected the line: $line" >&2
		failed=$((failed + 1))
	fi
}

expect pragma "\"pragma.defs\", line 9: type 'undefined_t' not defined"
expect illegal "\"illegal.defs\", line 5: illegal # directive"

[ "$failed" -eq 0 ] || exit 1
echo "mig directives test OK: 2 fixtures"
