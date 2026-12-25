#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Contract test for the xcrun replacement: `forge sdk` must answer every query
# XNU's makedefs makes, read out of the vendored MakeInc.cmd rather than from a
# list kept here, so a new query upstream fails this test instead of a build.
#
# The answers are native — forge reads its own staged sysroot and PATH — so the
# test builds forge once and drives the binary against a throwaway tree.
#
#   bash Tests/toolchain/xcrun/run.sh

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
makeinc="$root/Kernel/xnu/makedefs/MakeInc.cmd"
run="$root/.scratch/xcrun-test/$(date +%s)-$$"
fail=0

t() {
	if ! "$@" > /dev/null 2>&1; then
		echo "FAIL: $*" >&2
		fail=1
	fi
}

# forge resolves its tree from the working directory and its sysroot from
# build/<target>/sysroot, so the fixture is a minimal tree of exactly that.
tree="$run/tree"
sdk="$tree/build/x86_64-graphyx/sysroot"
mkdir -p "$sdk"

CARGO_TARGET_DIR="$run/target" cargo build --quiet --release \
	--manifest-path "$root/Tools/forge/Cargo.toml"
forge="$run/target/release/forge"

# Every `-show-sdk-*` verb the tree asks for, answered from the staged sysroot.
while read -r verb; do
	out=$(cd "$tree" && "$forge" sdk "$verb" 2>&1) || {
		echo "FAIL: forge sdk $verb -> $out" >&2
		fail=1
		continue
	}
	[ -n "$out" ] || {
		echo "FAIL: forge sdk $verb printed nothing" >&2
		fail=1
	}
done < <(grep -o '\-show-sdk-[a-z-]*' "$makeinc" | sort -u)

# `-show-sdk-path` must be the sysroot forge staged, to the byte.
got=$(cd "$tree" && "$forge" sdk --show-sdk-path)
[ "$got" = "$sdk" ] || {
	echo "FAIL: --show-sdk-path is '$got', want '$sdk'" >&2
	fail=1
}

# `-verbose` and `-sdk <name>` are passed by makedefs' verbose branch and must
# be tolerated, whichever spelling of the verb follows them.
t bash -c "cd '$tree' && '$forge' sdk -verbose -sdk macosx -show-sdk-path"

# `-find`: a tool that exists resolves to its absolute path; one that does not
# exits non-zero and prints nothing (makedefs reads that as "absent").
got=$(cd "$tree" && "$forge" sdk --find sh)
[ "$got" = "$(command -v sh)" ] || {
	echo "FAIL: --find sh is '$got'" >&2
	fail=1
}
if (cd "$tree" && "$forge" sdk --find no-such-tool-anywhere) > /dev/null 2>&1; then
	echo "FAIL: --find no-such-tool-anywhere succeeded" >&2
	fail=1
fi

# Every tool MakeInc.cmd wants must be answerable: exit 1 (absent) is fine,
# an error message about an unsupported query is not.
status=0
while read -r tool; do
	out=$(cd "$tree" && "$forge" sdk --find "$tool" 2>&1) || status=$?
	case $status in
	0 | 1) ;;
	*)
		echo "FAIL: --find $tool is an unsupported query (exit $status: $out)" >&2
		fail=1
		;;
	esac
	status=0
done < <(grep -o '\-find [a-z+]*' "$makeinc" | while read -r _ tool; do printf '%s\n' "$tool"; done | sort -u)

# An unknown query is a mistake in the caller, not an absent tool.
if (cd "$tree" && "$forge" sdk --frobnicate) > /dev/null 2>&1; then
	echo "FAIL: an unknown query was accepted" >&2
	fail=1
fi

[ "$fail" -eq 0 ] || {
	echo "xcrun contract: FAILED" >&2
	exit 1
}
echo "xcrun contract: every makedefs query is answered by forge sdk"
