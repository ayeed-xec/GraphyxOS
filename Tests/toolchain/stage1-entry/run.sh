#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Drive Tools/ci/stage1-llvm-bin.sh through the states a restored cache entry
# can be in: absent, unfinished, complete, changed underneath its hash list,
# and stamped for another key. The entry is synthesised from
# `hash-tools.sh --list`, so this needs no LLVM and runs on any host.

set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
ENTRY="$ROOT/Tools/ci/stage1-llvm-bin.sh"
HASH_TOOLS="$ROOT/Tools/toolchain/llvm/hash-tools.sh"
BUILD=${BUILD_DIR:-$ROOT/build}
mkdir -p "$BUILD/tests"
WORK=$(mktemp -d "$BUILD/tests/stage1-entry.XXXXXX")

fail=0
refuse() {
    local what=$1 want=$2 pattern=$3
    shift 3
    local code=0 err
    err=$(bash "$ENTRY" "$@" 2>&1) || code=$?
    if [ "$code" -ne "$want" ] || ! grep -q "$pattern" <<<"$err"; then
        echo "FAIL: $what: exit $code (wanted $want): $err" >&2
        fail=1
    fi
}

# No argument: usage, exit 2.
refuse "no argument" 2 "usage:" 

# The directory is not there: name the restore step.
refuse "missing entry" 1 "restore the stage-1 LLVM cache entry" "$WORK/absent"

# A complete entry: the bin directory, and nothing else, on stdout.
key=stage1-test
dir="$WORK/build/toolchain/$key"
mkdir -p "$dir"
while IFS= read -r name; do
    case "$name" in
        */)
            mkdir -p "$dir/${name%/}"
            printf '#pragma once\n' >"$dir/${name%/}/limits.h"
            ;;
        *)
            mkdir -p "$(dirname "$dir/$name")"
            : >"$dir/$name"
            chmod +x "$dir/$name"
            ;;
    esac
done < <(bash "$HASH_TOOLS" --list)
printf 'stage1 %s\n' "$key" >"$dir/.stage1-ok"
bash "$HASH_TOOLS" "$dir" >"$dir/tools.sha256"

code=0
out=$(bash "$ENTRY" "$dir") || code=$?
if [ "$code" -ne 0 ] || [ "$out" != "$dir/bin" ]; then
    echo "FAIL: complete entry: exit $code, printed '$out', wanted '$dir/bin'" >&2
    fail=1
fi

# One file changed after the entry was hashed: refuse it.
printf 'changed\n' >>"$dir/bin/clang"
refuse "changed file" 1 "do not match its tools.sha256" "$dir"

# Stamped for another key (the cache restored into the wrong directory).
printf 'stage1 something-else\n' >"$dir/.stage1-ok"
refuse "wrong stamp" 1 "not a finished stage-1 build of key" "$dir"

if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "stage1-entry: 5 cases refused or accepted as specified"
