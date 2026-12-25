#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Check a restored stage-1 LLVM cache entry and print its bin directory, for
# the gates and the boot smokes to put first on PATH (WP0.4: CI builds with
# the cached stage 1). The gate image has no compiler or linker of its own, so
# an entry that is missing, half-restored or corrupt must stop the run
# here rather than surface later as a confusing build error. Corruption is
# what this proves: `.stage1-ok` and `tools.sha256` live inside the entry, so
# an entry rewritten with a matching stamp and hash list passes here; only
# `stage1.sh --verify` rebuilds and compares.
#
# usage: stage1-llvm-bin.sh <build/toolchain/<key>>

set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <stage-1 LLVM directory>" >&2
    exit 2
fi
if [ ! -d "$1" ]; then
    echo "error: $1 does not exist; restore the stage-1 LLVM cache entry (stage1-llvm.yml builds it)" >&2
    exit 1
fi
dir=$(cd "$1" && pwd)
key=${dir##*/}

stamp=""
if [ -f "$dir/.stage1-ok" ]; then
    IFS= read -r stamp <"$dir/.stage1-ok" || true
fi
if [ "$stamp" != "stage1 $key" ]; then
    echo "error: $dir is not a finished stage-1 build of key $key (.stage1-ok says '${stamp}')" >&2
    exit 1
fi
# hash-tools.sh hashes the entry again, the tools and clang's resource
# headers, and its output must be the recorded file line for line: a truncated
# tools.sha256 or a changed file differs.
hash_tools="$(dirname "${BASH_SOURCE[0]}")/../toolchain/llvm/hash-tools.sh"
if ! now=$(bash "$hash_tools" "$dir") || [ "$now" != "$(<"$dir/tools.sha256")" ]; then
    echo "error: the files in $dir do not match its tools.sha256" >&2
    exit 1
fi
want=$(bash "$hash_tools" --list)
while IFS= read -r name; do
    case "$name" in
        bin/*)
            [ -x "$dir/$name" ] || {
                echo "error: $dir/$name is not executable" >&2
                exit 1
            }
            ;;
    esac
done <<<"$want"
echo "$dir/bin"
