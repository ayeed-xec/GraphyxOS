#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds a component whose generate step stages a directory, then changes, adds
# and removes files in it, at the top and in a subdirectory. After each change
# `forge build` must leave a copy equal to the source, and a build after that
# must find nothing to do.
#
# forge test sets FORGE to the forge that runs this script.
#
# Each run copies its tree to a new directory under forge-tests/ in BUILD_DIR
# (default: the generated build/). The files it removes are in that copy.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/forge-tests"
mkdir -p "$tests"
tree=$(mktemp -d "$tests/generate-dir.XXXXXX")
cp -R "$root/Tests/forge/generate-dir/." "$tree"
files="$tree/data/files"
# The fixture's own build directory, whatever BUILD_DIR the caller has.
out="$tree/build"

staged=0
idle=0
build() {
    BUILD_DIR="$out" "$FORGE" --root "$tree" build -t x86_64-graphyx data 2>&1
}
check() {
    local log
    log=$(build) || {
        printf '%s\n' "$log" >&2
        echo "generate-dir: $1: forge build failed" >&2
        exit 1
    }
    if ! diff -r "$files" "$out/x86_64-graphyx/data/gen/files" >&2; then
        echo "generate-dir: $1: the staged copy differs from the source" >&2
        exit 1
    fi
    staged=$((staged + 1))
    log=$(build)
    if ! grep -q '^ninja: no work to do' <<<"$log"; then
        printf '%s\n' "$log" >&2
        echo "generate-dir: $1: a second build ran again" >&2
        exit 1
    fi
    idle=$((idle + 1))
}

check "first build"
echo changed >"$files/top.txt"
check "changed file"
echo changed >"$files/sub/nested.txt"
check "changed nested file"
echo new >"$files/new.txt"
check "added file"
echo new >"$files/sub/new.txt"
check "added nested file"
rm "$files/new.txt"
check "removed file"
rm "$files/sub/new.txt"
check "removed nested file"
touch "$files/top.txt"
check "touched file"
echo "generate-dir: $((staged - 1)) changes staged, $idle rebuilds idle"
