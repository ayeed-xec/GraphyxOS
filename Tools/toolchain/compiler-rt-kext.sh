#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Stage-1 kernel builtins: libclang_rt.cc_kext.a, compiler-rt's builtins
# compiled for kernel code (x86_64, arm64, arm64e), built from the
# llvm-project pin of VENDORS and cached in
# build/toolchain/compiler-rt-kext-<key>/ under its own key
# (compiler-rt-kext/key.sh). xnu's link names the archive as -lcc_kext; it
# holds what the compiler calls for arithmetic the processor lacks (128-bit
# division and the like). It is a separate component from LLVM
# (stage1.sh): the LLVM cache entry and its resource directory are not
# touched.
#
# usage: compiler-rt-kext.sh [--verify] [--refetch] [--print-archive] [-j <jobs>]
#
#   (no flags)        fetch and build unless the cache entry exists
#   --verify          rebuild into a scratch directory and compare with the
#                     recorded archive.sha256, then re-hash the installed one
#   --refetch         fetch the pinned builtins again
#   --print-archive   print the archive's path for the current key and exit
#   -j <jobs>         compile jobs (default: the number of processors)
#
# The entry is laid out as the part of a clang resource directory the
# archive belongs to, lib/darwin/libclang_rt.cc_kext.a. A link gets it by
# that path. The clang driver also expands -lcc_kext to
# <resource-dir>/lib/darwin/libclang_rt.cc_kext.a, but drops the option
# without a word when the file is not there, so naming the path is the form
# that cannot silently link nothing.
#
# Each build and each verify works in a new
# build/toolchain/compiler-rt-kext-runs/ directory, left in place: nothing
# here deletes files (AGENTS.md). A finished build moves into the cache entry;
# an entry without a complete build is refused, not replaced.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
HERE="$SCRIPT_DIR/compiler-rt-kext"
ARCHIVE=lib/darwin/libclang_rt.cc_kext.a

USAGE="usage: compiler-rt-kext.sh [--verify] [--refetch] [--print-archive] [-j <jobs>]"
VERIFY=0
REFETCH=""
PRINT=0
JOBS=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --verify) VERIFY=1 ;;
        --refetch) REFETCH=--refetch ;;
        --print-archive) PRINT=1 ;;
        -j)
            shift
            JOBS=${1:-}
            case $JOBS in
                '' | *[!0-9]*)
                    echo "$USAGE" >&2
                    exit 2
                    ;;
            esac
            ;;
        *)
            echo "$USAGE" >&2
            exit 2
            ;;
    esac
    shift
done
[ -n "$JOBS" ] || JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

KEY=$(bash "$HERE/key.sh")
CACHE="$ROOT/build/toolchain/compiler-rt-kext-$KEY"
STAMP="$CACHE/.compiler-rt-kext-ok"
RUNS="$ROOT/build/toolchain/compiler-rt-kext-runs"

if [ "$PRINT" -eq 1 ]; then
    echo "$CACHE/$ARCHIVE"
    exit 0
fi

built() {
    [ -f "$STAMP" ] && [ "$(head -n 1 "$STAMP")" = "compiler-rt-kext $KEY" ] &&
        [ -f "$CACHE/archive.sha256" ]
}

check_installed() {
    (cd "$CACHE" && sha256sum --quiet -c archive.sha256) || {
        echo "error: $CACHE/$ARCHIVE does not match archive.sha256; rebuild" >&2
        return 1
    }
    echo "compiler-rt-kext OK: $KEY"
    echo "  archive: $CACHE/$ARCHIVE"
}

# build_into <run-dir>: <run-dir>/install is the finished entry.
build_into() {
    local run=$1
    bash "$HERE/build.sh" "$ROOT/build/vendor/compiler-rt-builtins" "$run/install" "$run/obj" "$JOBS"
    (cd "$run/install" && sha256sum "$ARCHIVE") >"$run/install/archive.sha256"
}

if [ "$VERIFY" -eq 1 ]; then
    built || {
        echo "error: compiler-rt-kext $KEY is not built; run Tools/toolchain/compiler-rt-kext.sh first" >&2
        exit 1
    }
    # shellcheck disable=SC2086 # $REFETCH is one optional flag
    bash "$HERE/fetch.sh" $REFETCH
    mkdir -p "$RUNS"
    run=$(mktemp -d "$RUNS/verify-$KEY.XXXXXX")
    build_into "$run"
    if ! diff -u "$CACHE/archive.sha256" "$run/install/archive.sha256"; then
        echo "error: verify: the rebuilt archive in $run differs from the recorded archive.sha256" >&2
        exit 1
    fi
    echo "compiler-rt-kext verify: rebuild matches the recorded hash ($run)"
    check_installed
    exit
fi

if built; then
    echo "compiler-rt-kext: cache hit $KEY"
    check_installed
    exit
fi

if [ -e "$CACHE" ]; then
    echo "error: $CACHE holds no complete build; move it aside and run again" >&2
    exit 1
fi
echo "compiler-rt-kext: cache key $KEY"
# shellcheck disable=SC2086
bash "$HERE/fetch.sh" $REFETCH
mkdir -p "$RUNS"
run=$(mktemp -d "$RUNS/$KEY.XXXXXX")
build_into "$run"
{
    echo "compiler-rt-kext $KEY"
    echo "commit: $(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo none)"
    echo "llvm-project: $(git -C "$ROOT/build/vendor/compiler-rt-builtins" rev-parse HEAD)"
} >"$run/install/.compiler-rt-kext-ok"
# mv -T renames onto a missing or empty directory and fails on a non-empty one,
# so an entry that another run completed meanwhile is never overwritten.
if ! mv -T "$run/install" "$CACHE" 2>"$run/mv.err"; then
    built || {
        cat "$run/mv.err" >&2
        echo "error: $CACHE appeared during the build and holds no complete build" >&2
        exit 1
    }
    echo "compiler-rt-kext: another run installed $KEY first; this build stays in $run"
fi
check_installed
