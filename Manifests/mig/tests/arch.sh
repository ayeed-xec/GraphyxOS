#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# `mig -arch arm64` on an x86_64 host must preprocess for arm64 (BUG-32): the
# driver turns -arch into a target triple, and never passes Apple clang's -arch
# flags, which Linux clang rejects. A clang that records its arguments replaces
# the real one, so the check reads exactly what mig would have run. With the
# real clang, a preprocessor error must fail mig even though clang still writes
# output that migcom accepts.
#
# usage: arch.sh [--work <dir>] [path/to/mig]
#
#   --work <dir>  a new or empty directory for the test's files (default: a new
#                 build/mig-arch.* in the tree); it is left for inspection,
#                 since nothing here deletes files (AGENTS.md)
#   path/to/mig   default: the stage-1 mig
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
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
DEFS=$ROOT/Tests/fixtures/mig/trivial.defs
DEPLOYMENT=""
read -r DEPLOYMENT <"$ROOT/Tools/forge/deployment-version" || true
[ -n "$DEPLOYMENT" ] || {
	echo "error: Tools/forge/deployment-version holds no version" >&2
	exit 1
}

[ -x "$MIG" ] || {
	echo "error: $MIG is not built; run 'forge bootstrap' or Tools/toolchain/buildtools.sh" >&2
	exit 1
}
# mig runs from the work directory below, so a relative path is made absolute.
MIG=$(cd "$(dirname "$MIG")" && pwd)/$(basename "$MIG")

if [ -z "$WORK" ]; then
	mkdir -p "$ROOT/build"
	WORK=$(mktemp -d "$ROOT/build/mig-arch.XXXXXX")
elif [ -n "$(ls -A "$WORK" 2>/dev/null)" ]; then
	echo "error: $WORK is not empty; give --work a new directory" >&2
	exit 1
fi
mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
mkdir -p "$WORK/shim"
cat >"$WORK/shim/clang" <<'SHIM'
#!/bin/sh
printf '%s\n' "$*" >>"${CLANG_LOG:?CLANG_LOG is not set}"
exit 1
SHIM
chmod 0755 "$WORK/shim/clang"

# shim_args <name> [VAR=value...] -- <mig arguments...>: the clang arguments
# mig passes with VAR=value in its environment. The shim fails, so mig stops
# at the preprocessor; that is the call judged.
shim_args() {
	local name=$1
	shift
	local env=()
	while [ "$1" != -- ]; do
		env+=("$1")
		shift
	done
	shift
	if (cd "$WORK" && env "${env[@]}" CLANG_LOG="$WORK/$name.log" PATH="$WORK/shim:$PATH" \
		"$MIG" "$@" "$DEFS" >"$WORK/$name.out" 2>"$WORK/$name.err"); then
		echo "error: $name: mig succeeded with a failing preprocessor" >&2
		exit 1
	fi
	[ -s "$WORK/$name.log" ] || {
		echo "error: $name: mig never ran clang; cannot judge the target" >&2
		cat "$WORK/$name.err" >&2
		exit 1
	}
	cat "$WORK/$name.log"
}

args=$(shim_args arm64 -- -arch arm64)
case $args in
*"--target=arm64-graphyx-macosx$DEPLOYMENT "*) ;;
*)
	echo "error: mig did not preprocess for arm64-graphyx-macosx$DEPLOYMENT: $args" >&2
	exit 1
	;;
esac
case $args in
*" -arch "*)
	echo "error: mig passed -arch to clang, which Linux clang rejects: $args" >&2
	exit 1
	;;
esac
case $args in
*x86_64*)
	echo "error: mig used the host arch instead of -arch arm64: $args" >&2
	exit 1
	;;
esac

# An exported variable named like one of mig.sh's options must not act as
# one: `target` in the environment once overrode -arch.
args=$(shim_args inherited "target=--target=x86_64-unknown-linux-gnu" -- -arch arm64)
case $args in
*"--target=arm64-graphyx-macosx$DEPLOYMENT "*) ;;
*)
	echo "error: an inherited target overrode -arch arm64: $args" >&2
	exit 1
	;;
esac

# Given neither -arch nor -target, mig names no target: clang preprocesses
# for the host it runs on (build.sh), never for a guessed one.
args=$(shim_args no-arch --)
case $args in
*--target*)
	echo "error: mig named a target without -arch or -target: $args" >&2
	exit 1
	;;
esac

{
	cat "$DEFS"
	printf '#error planted\n'
} >"$WORK/error.defs"
if (cd "$WORK" && "$MIG" -I"$ROOT/Manifests/mig/include" -I"$ROOT/Kernel/xnu/osfmk" \
	-header /dev/null -user /dev/null -server /dev/null error.defs >"$WORK/error.out" 2>&1); then
	echo "error: mig exited 0 although the preprocessor failed: $(cat "$WORK/error.out")" >&2
	exit 1
fi

echo "mig arch test OK: -arch arm64 became --target=arm64-graphyx-macosx$DEPLOYMENT, whatever the environment holds, and no -arch means no target; a preprocessor error fails mig"
