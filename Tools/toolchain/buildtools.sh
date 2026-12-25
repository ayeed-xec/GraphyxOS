#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Stage-1 build tools: byacc, unifdef, patchseries, mkfat, elf2pe, mig and migcom,
# cached in build/toolchain/buildtools-<key>/ under their own key
# (buildtools/key.sh). This is a separate component from LLVM (stage1.sh):
# the two keys share only the fetch and host-tool helpers, so either
# component can change without rebuilding the other (each records the
# compiler that builds it).
#
# usage: buildtools.sh [--verify] [--refetch] [--print-bin]
#
#   (no flags)    fetch and build unless the cache entry exists
#   --verify      rebuild into a scratch directory and compare its hashes with
#                 the recorded tools.sha256, then re-hash the installed tools
#   --refetch     fetch the pinned byacc and unifdef trees again
#   --print-bin   print the bin directory for the current key and exit
#
# Each build and each verify works in a new build/toolchain/buildtools-runs/
# directory, and each fetch in a new build/vendor-runs/ one (fetch.sh). They
# are left in place, since nothing here deletes files (AGENTS.md), and grow by
# one directory per run; they are generated, so removing them is the user's
# call. A finished build moves into the cache entry; an entry without a
# complete build is refused, not replaced.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
HERE="$SCRIPT_DIR/buildtools"

VERIFY=0
REFETCH=""
PRINT_BIN=0
for arg in "$@"; do
    case "$arg" in
        --verify) VERIFY=1 ;;
        --refetch) REFETCH=--refetch ;;
        --print-bin) PRINT_BIN=1 ;;
        *)
            echo "usage: buildtools.sh [--verify] [--refetch] [--print-bin]" >&2
            exit 2
            ;;
    esac
done

KEY=$(bash "$HERE/key.sh")
CACHE="$ROOT/build/toolchain/buildtools-$KEY"
STAMP="$CACHE/.buildtools-ok"
RUNS="$ROOT/build/toolchain/buildtools-runs"

if [ "$PRINT_BIN" -eq 1 ]; then
    echo "$CACHE/bin"
    exit 0
fi

built() {
    [ -f "$STAMP" ] && [ "$(head -n 1 "$STAMP")" = "buildtools $KEY" ] &&
        [ -f "$CACHE/tools.sha256" ]
}

check_installed() {
    (cd "$CACHE" && sha256sum --quiet -c tools.sha256) || {
        echo "error: installed build tools in $CACHE do not match tools.sha256; rebuild" >&2
        return 1
    }
    "$CACHE/bin/byacc" -V >/dev/null 2>&1
    "$CACHE/bin/unifdef" -V >/dev/null 2>&1
    "$CACHE/bin/bmake" -V MAKE_VERSION >/dev/null 2>&1
    "$CACHE/bin/config" >/dev/null 2>&1 </dev/null || true
    echo "buildtools OK: $KEY"
    echo "  bin: $CACHE/bin"
}

fetch_sources() {
    bash "$HERE/fetch.sh" byacc $REFETCH
    bash "$HERE/fetch.sh" unifdef $REFETCH
    bash "$HERE/fetch.sh" bmake $REFETCH
    bash "$HERE/fetch.sh" chimerautils $REFETCH
}

if [ "$VERIFY" -eq 1 ]; then
    built || {
        echo "error: build tools $KEY are not built; run 'forge bootstrap' first" >&2
        exit 1
    }
    fetch_sources
    mkdir -p "$RUNS"
    run=$(mktemp -d "$RUNS/verify-$KEY.XXXXXX")
    bash "$HERE/build.sh" "$run/install" "$run/obj"
    if ! diff -u "$CACHE/tools.sha256" "$run/install/tools.sha256"; then
        echo "error: verify: the rebuilt tools in $run differ from the recorded tools.sha256" >&2
        exit 1
    fi
    echo "buildtools verify: rebuild matches the recorded hashes ($run)"
    check_installed
    exit
fi

if built; then
    echo "buildtools: cache hit $KEY"
    check_installed
    exit
fi

if [ -e "$CACHE" ]; then
    echo "error: $CACHE holds no complete build; move it aside and run again" >&2
    exit 1
fi
echo "buildtools: cache key $KEY"
fetch_sources
mkdir -p "$RUNS"
run=$(mktemp -d "$RUNS/$KEY.XXXXXX")
bash "$HERE/build.sh" "$run/install" "$run/obj"
{
    echo "buildtools $KEY"
    echo "commit: $(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo none)"
    for name in byacc unifdef bmake chimerautils; do
        mapfile -t pin < <(bash "$HERE/vendor-pin.sh" "$name")
        echo "$name: ${pin[1]} ${pin[2]}"
    done
} >"$run/install/.buildtools-ok"
# mv -T renames onto a missing or empty directory and fails on a non-empty one,
# so an entry that another run completed meanwhile is never overwritten; that
# run's complete build is taken instead, and this one stays in $run.
if ! mv -T "$run/install" "$CACHE" 2>"$run/mv.err"; then
    built || {
        cat "$run/mv.err" >&2
        echo "error: $CACHE appeared during the build and holds no complete build" >&2
        exit 1
    }
    echo "buildtools: another run installed $KEY first; this build stays in $run"
fi
check_installed
