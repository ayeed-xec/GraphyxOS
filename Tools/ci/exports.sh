#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare a framework's exports (CoreFoundation's without --framework), for each architecture,
# with the parity list in Docs/spec/<framework>-exports.md. A name marked built that
# the framework does not export is a lost export; an export the list does not
# mark is unlisted. Both fail.
#
# Usage: Tools/ci/exports.sh [--framework NAME] [--build-dir DIR] [--list FILE] [--archs "a b"]
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
framework=CoreFoundation
list=
build_dir=${BUILD_DIR:-$root/build}
archs=(x86_64-graphyx arm64-graphyx)

while [ "$#" -gt 0 ]; do
    case $1 in
    --build-dir) build_dir=$2; shift 2 ;;
    --framework) framework=$2; shift 2 ;;
    --list) list=$2; shift 2 ;;
    --archs) read -r -a archs <<<"$2"; shift 2 ;;
    -h | --help)
        head -n 12 "$0" | tail -n 5
        exit 0
        ;;
    *)
        echo "error: exports.sh: unknown argument $1" >&2
        exit 1
        ;;
    esac
done

list=${list:-$root/Docs/spec/$framework-exports.md}
[ -f "$list" ] || {
    echo "error: export list not found: $list" >&2
    exit 1
}

nm_bin=${LLVM_NM:-}
if [ -z "$nm_bin" ]; then
    for candidate in "$(command -v llvm-nm || true)" \
        "$root/.scratch/tools/LLVM-19.1.7-Linux-X64/bin/llvm-nm"; do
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
trap 'rm -f "$parsed"' EXIT
cat=""
# The backticks and the dollar sign are the list's own text, not shell syntax.
# shellcheck disable=SC2016
symbol_pat='`(_[A-Za-z0-9_$]+)`'
while IFS= read -r line; do
    h=${line,,}
    case $h in
    '## '*)
        h=${h#'## '}
        cat=${h%% *}
        continue
        ;;
    esac
    case $cat in
    built | gap-icu | gap-objc4 | gap-daemon | gap-other) ;;
    *) continue ;;
    esac
    rest=$line
    while [[ $rest =~ $symbol_pat ]]; do
        printf '%s\t%s\n' "$cat" "${BASH_REMATCH[1]}"
        rest=${rest#*"${BASH_REMATCH[0]}"}
    done
done <"$list" >"$parsed"

count() {
    local c=0 t _
    while IFS=$'\t' read -r t _; do
        if [ "$t" = "$1" ]; then
            c=$((c + 1))
        fi
    done <"$parsed"
    printf '%s\n' "$c"
}

built=$(count built)
n_icu=$(count gap-icu)
n_objc4=$(count gap-objc4)
n_daemon=$(count gap-daemon)
n_other=$(count gap-other)
total=$((built + n_icu + n_objc4 + n_daemon + n_other))

dupes=$(cut -f2 "$parsed" | LC_ALL=C sort | uniq -d)
[ -z "$dupes" ] || {
    echo "error: symbols listed more than once:" >&2
    printf '  %s\n' "$dupes" >&2
    exit 1
}

summary=$(grep -E '^Total: [0-9]+; built [0-9]+; gap-icu [0-9]+; gap-objc4 [0-9]+; gap-daemon [0-9]+; gap-other [0-9]+$' "$list" | head -1 || true)
want="Total: $total; built $built; gap-icu $n_icu; gap-objc4 $n_objc4; gap-daemon $n_daemon; gap-other $n_other"
if [ "$summary" != "$want" ]; then
    echo "error: summary in $list is '${summary:-missing}', parsed '$want'" >&2
    exit 1
fi

while IFS=$'\t' read -r t s; do
    if [ "$t" = built ]; then
        printf '%s\n' "$s"
    fi
done <"$parsed" | LC_ALL=C sort -u >"$parsed.built"

failed=0
for arch in "${archs[@]}"; do
    fw=$build_dir/$arch/$framework/$framework.framework/Versions/A/$framework
    if [ ! -f "$fw" ]; then
        echo "error: $arch: framework not built at $fw" >&2
        failed=1
        continue
    fi
    actual=$(mktemp)
    "$nm_bin" -gUj "$fw" | LC_ALL=C sort -u >"$actual"
    missing=$(comm -23 "$parsed.built" "$actual")
    unlisted=$(comm -13 "$parsed.built" "$actual")
    exported=$(wc -l <"$actual" | tr -d ' ')
    if [ -z "$missing" ] && [ -z "$unlisted" ]; then
        echo "$framework $arch: $exported exports, all $built built names present, no unlisted exports"
    else
        failed=1
        echo "error: $framework $arch: expected $built built exports, found $exported" >&2
        if [ -n "$missing" ]; then
            echo "error: built but missing from the framework ($(grep -c . <<<"$missing")):" >&2
            printf '  %s\n' "$missing" >&2
        fi
        if [ -n "$unlisted" ]; then
            echo "error: exported but not listed as built ($(grep -c . <<<"$unlisted")):" >&2
            printf '  %s\n' "$unlisted" >&2
        fi
    fi
    rm -f "$actual"
done

echo "$want"
exit "$failed"
