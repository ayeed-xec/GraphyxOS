#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Stage-1 Apple linker: ld64 and the cctools static archiver and strip, built
# from the cctools-port tree VENDORS pins and linked against the pinned libdispatch,
# cached in build/toolchain/ld64-<key>/ under their own key (ld64/key.sh).
# This is the linker of record for static executables, the kernel and kexts
# (ADR-04): ld64.lld implements none of -kernel, -static, -r, -alias_list,
# -segaddr, -image_base, -seg_page_size, -segment_order. It is a separate
# component from LLVM (stage1.sh) and from the build tools (buildtools.sh);
# the three keys share only the fetch and host-tool helpers.
#
# usage: ld64.sh [--verify] [--refetch] [--print-bin] [-j <jobs>]
#
#   (no flags)    fetch and build unless the cache entry exists
#   --verify      rebuild into a scratch directory and compare its hashes with
#                 the recorded tools.sha256, then re-hash the installed tools
#   --refetch     fetch the pinned cctools-port and libdispatch trees again
#   --print-bin   print the tool directory for the current key and exit
#   -j <jobs>     compile jobs (default: the number of processors)
#
# The entry holds usr/bin/{ld64,cctools-libtool,cctools-strip}; ld64/build.sh
# says why these three, why the prefix, and why not cctools' nm and lipo. The tools sit under usr/
# and not in a bin/ of the entry itself: forge takes the newest
# build/toolchain/*/bin for the build tools (Tools/forge/src/bootstrap.rs), and
# this entry must never be mistaken for them. A caller passes the linker to
# clang as --ld-path=<dir>/ld64; it is never put on PATH under the name the
# driver would look up by itself.
#
# Each build and each verify works in a new build/toolchain/ld64-runs/
# directory, and each fetch in a new build/vendor-runs/ one (fetch-pruned.sh).
# They are left in place, since nothing here deletes files (AGENTS.md), and
# grow by one directory per run; they are generated, so removing them is the
# user's call. A finished build moves into the cache entry; an entry without a
# complete build is refused, not replaced.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
HERE="$SCRIPT_DIR/ld64"

USAGE="usage: ld64.sh [--verify] [--refetch] [--print-bin] [-j <jobs>]"
VERIFY=0
REFETCH=""
PRINT_BIN=0
JOBS=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --verify) VERIFY=1 ;;
        --refetch) REFETCH=--refetch ;;
        --print-bin) PRINT_BIN=1 ;;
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
CACHE="$ROOT/build/toolchain/ld64-$KEY"
STAMP="$CACHE/.ld64-ok"
RUNS="$ROOT/build/toolchain/ld64-runs"

if [ "$PRINT_BIN" -eq 1 ]; then
    echo "$CACHE/usr/bin"
    exit 0
fi

built() {
    [ -f "$STAMP" ] && [ "$(head -n 1 "$STAMP")" = "ld64 $KEY" ] &&
        [ -f "$CACHE/tools.sha256" ]
}

check_installed() {
    (cd "$CACHE" && sha256sum --quiet -c tools.sha256) || {
        echo "error: installed tools in $CACHE do not match tools.sha256; rebuild" >&2
        return 1
    }
    # ld64 prints its version on stderr and exits 0; the archiver is asked
    # for the same, and names the cctools release. cctools' strip has no
    # version option, so its hash above is the whole check.
    "$CACHE/usr/bin/ld64" -v >/dev/null 2>&1
    "$CACHE/usr/bin/cctools-libtool" -V >/dev/null 2>&1
    echo "ld64 OK: $KEY"
    echo "  bin: $CACHE/usr/bin"
}

fetch_sources() {
    # shellcheck disable=SC2086 # $REFETCH is one optional flag
    bash "$SCRIPT_DIR/libdispatch/fetch.sh" $REFETCH
    # shellcheck disable=SC2086
    bash "$HERE/fetch.sh" $REFETCH
}

# build_into <run-dir>: libdispatch first, since ld64 links it statically,
# then ld64 and the archiver; <run-dir>/install is the finished entry.
build_into() {
    local run=$1
    bash "$SCRIPT_DIR/libdispatch/build.sh" "$ROOT/build/vendor/libdispatch" \
        "$run/libdispatch" "$run/obj-libdispatch" "$JOBS"
    DISPATCH_PREFIX="$run/libdispatch" bash "$HERE/build.sh" \
        "$ROOT/build/vendor/cctools-port" "$run/install" "$run/obj" "$JOBS"
    bash "$HERE/hash-tools.sh" "$run/install" >"$run/install/tools.sha256"
}

if [ "$VERIFY" -eq 1 ]; then
    built || {
        echo "error: ld64 $KEY is not built; run Tools/toolchain/ld64.sh first" >&2
        exit 1
    }
    fetch_sources
    mkdir -p "$RUNS"
    run=$(mktemp -d "$RUNS/verify-$KEY.XXXXXX")
    build_into "$run"
    if ! diff -u "$CACHE/tools.sha256" "$run/install/tools.sha256"; then
        echo "error: verify: the rebuilt tools in $run differ from the recorded tools.sha256" >&2
        exit 1
    fi
    echo "ld64 verify: rebuild matches the recorded hashes ($run)"
    check_installed
    exit
fi

if built; then
    echo "ld64: cache hit $KEY"
    check_installed
    exit
fi

if [ -e "$CACHE" ]; then
    echo "error: $CACHE holds no complete build; move it aside and run again" >&2
    exit 1
fi
echo "ld64: cache key $KEY"
fetch_sources
mkdir -p "$RUNS"
run=$(mktemp -d "$RUNS/$KEY.XXXXXX")
build_into "$run"
{
    echo "ld64 $KEY"
    echo "commit: $(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo none)"
    echo "cctools-port: $(git -C "$ROOT/build/vendor/cctools-port" rev-parse HEAD)"
    echo "libdispatch: $(git -C "$ROOT/build/vendor/libdispatch" rev-parse HEAD)"
} >"$run/install/.ld64-ok"
# mv -T renames onto a missing or empty directory and fails on a non-empty one,
# so an entry that another run completed meanwhile is never overwritten; that
# run's complete build is taken instead, and this one stays in $run.
if ! mv -T "$run/install" "$CACHE" 2>"$run/mv.err"; then
    built || {
        cat "$run/mv.err" >&2
        echo "error: $CACHE appeared during the build and holds no complete build" >&2
        exit 1
    }
    echo "ld64: another run installed $KEY first; this build stays in $run"
fi
check_installed
