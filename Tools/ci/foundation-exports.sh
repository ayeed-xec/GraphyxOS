#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare the Foundation.framework exports in Docs/spec/Foundation-exports.md
# with the link stub Manifests/Foundation/Foundation.tbd, and with the built
# dylib. Without --build-dir a dylib that is not built is passed over.
#
# Usage: Tools/ci/foundation-exports.sh [--build-dir DIR] [--archs "a b"]
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
build_dir=${BUILD_DIR:-$root/build}
required=0
archs=(x86_64-graphyx arm64-graphyx)

while [ "$#" -gt 0 ]; do
    case $1 in
    --build-dir) build_dir=$2 required=1; shift 2 ;;
    --archs) read -r -a archs <<<"$2"; shift 2 ;;
    *)
        echo "usage: Tools/ci/foundation-exports.sh [--build-dir DIR] [--archs \"a b\"]" >&2
        exit 2
        ;;
    esac
done

spec=$root/Docs/spec/Foundation-exports.md
stub=$root/Manifests/Foundation/Foundation.tbd
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
failed=0

listed() {
    local line group='' name
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
        '## Gap'*) break ;;
        '## '*) group='' ;;
        'Both targets:') group=$1 ;;
        'x86_64 only:') group=x86_64 ;;
        'arm64 only:') group=arm64 ;;
        '  `'*)
            [ "$group" = "$1" ] || continue
            line=${line//[\`,]/}
            for name in $line; do printf '%s\n' "$name"; done
            ;;
        esac
    done <"$spec"
}

stubbed() {
    local line applies=0 name inside=0
    while IFS= read -r line; do
        case $line in
        '  - targets:'*)
            applies=0
            [[ $line != *"$1-macos"* ]] || applies=1
            continue
            ;;
        '    symbols:'*) inside=1 line=${line#*[} ;;
        esac
        [ "$inside$applies" = 11 ] || continue
        [[ $line != *']'* ]] || inside=0
        line=${line//[\',\]]/}
        for name in $line; do printf '%s\n' "$name"; done
    done <"$stub"
}

same() {
    local what=$1 expected=$2 found=$3 symbol
    while IFS= read -r symbol; do
        [ -n "$symbol" ] || continue
        if ! grep -qxF -- "$symbol" "$found"; then
            echo "foundation-exports: $what: $symbol is not in both" >&2
            failed=$((failed + 1))
        fi
    done < <(sort -u "$expected" "$found")
}

for arch in x86_64 arm64; do
    listed "$arch" | sort -u >"$work/listed"
    stubbed "$arch" | sort -u >"$work/stubbed"
    same "$arch stub and spec" "$work/listed" "$work/stubbed"
done

nm_bin=${LLVM_NM:-$(command -v llvm-nm || true)}
for target in "${archs[@]}"; do
    dylib=$build_dir/$target/Foundation/Foundation.framework/Versions/C/Foundation
    if [ ! -f "$dylib" ]; then
        [ "$required" -eq 1 ] || continue
        echo "error: $dylib is not built" >&2
        exit 1
    fi
    [ -n "$nm_bin" ] || {
        echo "error: llvm-nm not found; set LLVM_NM" >&2
        exit 1
    }
    arch=${target%%-*}
    listed "$arch" | sort -u >"$work/listed"
    "$nm_bin" --defined-only --extern-only --format=just-symbols "$dylib" | sort -u >"$work/built"
    same "$arch built dylib and spec" "$work/listed" "$work/built"
done

if [ "$failed" -ne 0 ]; then
    echo "foundation-exports: $failed mismatches" >&2
    exit 1
fi
echo "foundation-exports: OK"
