#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare libedit.3.dylib's exports with Docs/spec/libedit-exports.md and with
# Libraries/libedit/unexports, for each architecture. A listed name the dylib
# does not export is a lost export; an export the list does not name is
# unlisted; an export named in unexports is a leaked private symbol.
#
# Usage: Tools/ci/libedit-exports.sh [--build-dir DIR] [--archs "a b"]
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
list=$root/Docs/spec/libedit-exports.md
unexports=$root/Libraries/libedit/unexports
build_dir=${BUILD_DIR:-$root/build}
archs=(x86_64-graphyx arm64-graphyx)

while [ "$#" -gt 0 ]; do
    case $1 in
    --build-dir) build_dir=$2; shift 2 ;;
    --archs) read -r -a archs <<<"$2"; shift 2 ;;
    -h | --help)
        head -n 10 "$0" | tail -n 3
        exit 0
        ;;
    *)
        echo "error: libedit-exports.sh: unknown argument $1" >&2
        exit 1
        ;;
    esac
done

[ -f "$list" ] || {
    echo "error: export list not found: $list" >&2
    exit 1
}

nm_bin=${LLVM_NM:-}
if [ -z "$nm_bin" ]; then
    for candidate in "$(command -v llvm-nm || true)" \
        "$root/build/toolchain/stock-llvm-21.1.6/bin/llvm-nm"; do
        if [ -n "$candidate" ] && [ -x "$candidate" ]; then
            nm_bin=$candidate
            break
        fi
    done
fi
[ -n "$nm_bin" ] || {
    echo "error: llvm-nm not found; set LLVM_NM" >&2
    exit 1
}

parsed=$(mktemp)
trap 'rm -f "$parsed" "$parsed.built"' EXIT
cat=""
# The backticks are the list's own text, not shell syntax.
# shellcheck disable=SC2016
symbol_pat='`(_[A-Za-z0-9_$]+)`'
while IFS= read -r line; do
    h=${line,,}
    case $h in
    '## '*)
        cat=${h#'## '}
        cat=${cat%% *}
        continue
        ;;
    esac
    [ "$cat" = built ] || continue
    rest=$line
    while [[ $rest =~ $symbol_pat ]]; do
        printf '%s\n' "${BASH_REMATCH[1]}" >>"$parsed"
        rest=${rest#*"${BASH_REMATCH[0]}"}
    done
done <"$list"

built=$(grep -c . "$parsed" || true)
summary=$(grep -E '^Total: [0-9]+; built [0-9]+$' "$list" | head -1 || true)
want="Total: $built; built $built"
if [ "$summary" != "$want" ]; then
    echo "error: summary in $list is '${summary:-missing}', parsed '$want'" >&2
    exit 1
fi
LC_ALL=C sort -u "$parsed" >"$parsed.built"

failed=0
for arch in "${archs[@]}"; do
    lib=$build_dir/$arch/libedit/libedit.3.dylib
    if [ ! -f "$lib" ]; then
        echo "error: $arch: dylib not built at $lib" >&2
        failed=1
        continue
    fi
    actual=$(mktemp)
    "$nm_bin" -gUj "$lib" | LC_ALL=C sort -u >"$actual"
    missing=$(comm -23 "$parsed.built" "$actual" || true)
    unlisted=$(comm -13 "$parsed.built" "$actual" || true)
    leaked=$(comm -12 "$actual" <(LC_ALL=C sort -u "$unexports") || true)
    exported=$(wc -l <"$actual" | tr -d ' ')
    if [ -z "$missing" ] && [ -z "$unlisted" ] && [ -z "$leaked" ]; then
        echo "libedit $arch: $exported exports, all $built names present, no unlisted or private exports"
    else
        failed=1
        echo "error: libedit $arch: expected $built exports, found $exported" >&2
        # No sed or awk to indent: the host-tool gate keeps GPL tools out.
        if [ -n "$missing" ]; then
            echo "error: listed but missing from the dylib:" >&2
            while IFS= read -r symbol; do
                printf '  %s\n' "$symbol"
            done <<< "$missing" >&2
        fi
        if [ -n "$unlisted" ]; then
            echo "error: exported but not listed:" >&2
            while IFS= read -r symbol; do
                printf '  %s\n' "$symbol"
            done <<< "$unlisted" >&2
        fi
        if [ -n "$leaked" ]; then
            echo "error: private symbols exported (named in unexports):" >&2
            while IFS= read -r symbol; do
                printf '  %s\n' "$symbol"
            done <<< "$leaked" >&2
        fi
    fi
    rm -f "$actual"
done

echo "$want"
exit "$failed"
