#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Stage-1 toolchain driver: fetch, build and verify the LLVM stage-1 tools with
# a cache keyed by a content hash over every input (llvm/key.sh). A change to
# any input produces a new cache directory, so a toolchain is never reused
# across a pin or build-rule change (SYSTEM-DESIGN.md S02 stage-1/D8).
#
# usage: stage1.sh [--verify] [--refetch] [-j <jobs>]
#
#   (no flags)      fetch and build into build/toolchain/<key>/ unless cached
#   --verify        rebuild from source into a scratch directory, compare its
#                   tools.sha256 with the recorded one, then re-hash the
#                   installed files (used by forge bootstrap --verify)
#   --refetch       fetch the pinned source again before a build
#   -j <jobs>       parallel compile jobs passed to the build
#
# Each build and each verify works in a new build/toolchain/stage1-runs/
# directory, and each fetch in a new build/vendor-runs/ one (llvm/fetch.sh).
# They are left in place, since nothing here deletes files (AGENTS.md), and
# grow by one directory per run; they are generated, so removing them is the
# user's call. A finished build moves into the cache entry; an entry without a
# complete build is refused, not replaced.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# stage1.sh lives in <root>/Tools/toolchain; the repository root is two up.
TREE="$(cd "$SCRIPT_DIR/../.." && pwd)"

VERIFY=0
REFETCH=""
JOBS=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        --verify) VERIFY=1 ;;
        --refetch) REFETCH=--refetch ;;
        -j)
            shift
            if ! { [ "${1:-}" ] && [ "$1" -eq "$1" ] 2>/dev/null; }; then
                echo "usage: stage1.sh [--verify] [--refetch] [-j <jobs>]" >&2
                exit 2
            fi
            JOBS=("$1")
            ;;
        *) echo "usage: stage1.sh [--verify] [--refetch] [-j <jobs>]" >&2; exit 2 ;;
    esac
    shift
done

# The cache key: content hash over every file that determines what gets built,
# plus the host tools (llvm/key.sh owns both lists).
HASH=$(bash "$SCRIPT_DIR/llvm/key.sh" "$SCRIPT_DIR")
CACHE="$TREE/build/toolchain/$HASH"
STAMP="$CACHE/.stage1-ok"
RUNS="$TREE/build/toolchain/stage1-runs"
SRC="$TREE/build/vendor/llvm-project"

# pin_summary: the Tag and Commit lines of the pin, re-indented for the stamp.
pin_summary() {
    local line
    while IFS= read -r line; do
        case $line in
            "* Tag: "*) printf '  Tag: %s\n' "${line#"* Tag: "}" ;;
            "* Commit: "*) printf '  Commit: %s\n' "${line#"* Commit: "}" ;;
        esac
    done <"$SCRIPT_DIR/llvm/_PROVENANCE"
}

built() {
    [ -f "$STAMP" ] && [ "$(head -n 1 "$STAMP")" = "stage1 $HASH" ] &&
        [ -f "$CACHE/tools.sha256" ]
}

# check_installed: the files in the entry still hash to its tools.sha256, by
# the same script that wrote it, and the tools run.
check_installed() {
    local now
    if ! now=$(bash "$SCRIPT_DIR/llvm/hash-tools.sh" "$CACHE") ||
        [ "$now" != "$(<"$CACHE/tools.sha256")" ]; then
        echo "error: stage-1 files in $CACHE do not match tools.sha256; rebuild" >&2
        return 1
    fi
    for tool in clang ld.lld ld64.lld llvm-ar llvm-nm llvm-symbolizer llvm-readtapi; do
        "$CACHE/bin/$tool" --version >/dev/null || {
            echo "error: $tool does not run; rebuild" >&2
            return 1
        }
    done
    echo "stage1 verify OK: $HASH"
    echo "  clang: $("$CACHE/bin/clang" -dumpversion)"
    echo "  dir:   $CACHE"
}

if [ "$VERIFY" -eq 1 ]; then
    # GAP-55: verify must not trust what a previous run wrote. It rebuilds
    # from the pinned source in a new directory and compares the fresh
    # tools.sha256 with the recorded one; only an exact match passes. It
    # compares against a built entry, so say that instead of spending a full
    # rebuild to report a missing file as a hash mismatch. forge bootstrap
    # --verify fetches (with --refetch if asked) before this; the fetch here
    # only checks that the source is the pinned, pruned tree.
    built || {
        echo "error: stage-1 toolchain $HASH is not built (no $STAMP); run 'forge bootstrap' first" >&2
        exit 1
    }
    bash "$SCRIPT_DIR/llvm/fetch.sh"
    mkdir -p "$RUNS"
    run=$(mktemp -d "$RUNS/verify-$HASH.XXXXXX")
    bash "$SCRIPT_DIR/llvm/build.sh" "$SRC" "$run/install" "$run/obj" "${JOBS[@]}" ||
        { echo "error: verify rebuild in $run failed" >&2; exit 1; }
    if ! diff -u "$CACHE/tools.sha256" "$run/install/tools.sha256" >&2; then
        echo "error: verify: the rebuild in $run differs from the recorded tools.sha256" >&2
        exit 1
    fi
    echo "stage1 verify: rebuild matches the recorded hashes ($run)"
    check_installed
    exit
fi

if built; then
    echo "stage1: cache hit $HASH"
    check_installed
    exit
fi

if [ -e "$CACHE" ]; then
    echo "error: $CACHE holds no complete build; move it aside and run again" >&2
    exit 1
fi

echo "stage1: cache key $HASH"
bash "$SCRIPT_DIR/llvm/fetch.sh" $REFETCH
mkdir -p "$RUNS"
run=$(mktemp -d "$RUNS/$HASH.XXXXXX")
bash "$SCRIPT_DIR/llvm/build.sh" "$SRC" "$run/install" "$run/obj" "${JOBS[@]}"
{
    echo "stage1 $HASH"
    echo "commit: $(git -C "$TREE" rev-parse HEAD 2>/dev/null || echo none)"
    echo "date:   $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "pin:    $(pin_summary)"
} >"$run/install/.stage1-ok"
# mv -T renames onto a missing or empty directory and fails on a non-empty one,
# so an entry that another run completed meanwhile is never overwritten; that
# run's complete build is taken instead, and this one stays in $run.
if ! mv -T "$run/install" "$CACHE" 2>"$run/mv.err"; then
    built || {
        cat "$run/mv.err" >&2
        echo "error: $CACHE appeared during the build and holds no complete build" >&2
        exit 1
    }
    echo "stage1: another run installed $HASH first; this build stays in $run"
fi
check_installed
