#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build byacc from its fetched pin with the patches in patches/series applied.
# byacc's skeleton is compiled into the binary (yaccpar.c), so a patch to it
# changes every parser `byacc` writes; the fetched tree in build/vendor stays
# pristine and the patched copy lives in the object directory.
#
# usage: build.sh <vendor-src> <out-bin> <work-dir>
#
# <out-bin> is the byacc to write, <work-dir> must be new or empty. The patches
# are applied with patchseries, taken from PATH or from $PATCHSERIES. Nothing here
# deletes files (AGENTS.md).

set -euo pipefail

if [ "$#" -ne 3 ]; then
    echo "usage: $0 <vendor-src> <out-bin> <work-dir>" >&2
    exit 2
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PATCHES="$SCRIPT_DIR/patches"
SRC=$1
OUT_BIN=$2
WORK=$3
PATCHSERIES=${PATCHSERIES:-patchseries}

[ -f "$SRC/main.c" ] || {
    echo "error: $SRC holds no byacc; fetch the tree first (fetch.sh)" >&2
    exit 1
}
if [ -n "$(ls -A "$WORK" 2>/dev/null)" ]; then
    echo "error: $WORK is not empty; build into a new directory" >&2
    exit 1
fi
mkdir -p "$WORK"
cp -R "$SRC"/. "$WORK/"

cd "$WORK"
applied=0
while IFS= read -r entry; do
    case "$entry" in
        "" | "#"*) continue ;;
    esac
    [ -f "$PATCHES/$entry" ] || {
        echo "error: patches/series names $entry, which does not exist" >&2
        exit 1
    }
    "$PATCHSERIES" -p1 "$PATCHES/$entry" || {
        echo "error: $entry does not apply to the pristine tree; fix the series" >&2
        exit 1
    }
    applied=$((applied + 1))
done <"$PATCHES/series"
[ "$applied" -gt 0 ] || {
    echo "error: patches/series names no patch" >&2
    exit 1
}

# The lines the series exists for: a skeleton that grows its stack with a bare
# `realloc` is expanded by a three-argument realloc macro in the grammar.
grep -q '(realloc)(' yaccpar.c || {
    echo "error: yaccpar.c still calls realloc bare; the series did not reach it" >&2
    exit 1
}

byacc_srcs=(closure.c error.c graph.c lalr.c lr0.c main.c mkpar.c mstring.c
    output.c reader.c yaccpar.c symtab.c verbose.c warshall.c)
clang -O2 -g0 -fuse-ld=lld "-ffile-prefix-map=$WORK=/obj" \
    -DHAVE_CONFIG_H -I"$SCRIPT_DIR" -I. -o "$OUT_BIN" "${byacc_srcs[@]}"
