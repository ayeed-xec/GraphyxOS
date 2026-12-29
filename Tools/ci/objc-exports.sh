#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare the exports of libobjc.A.dylib with Docs/spec/libobjc-exports.md, which
# lists each under the file that declares it, and with the link stub
# Manifests/objc4/libobjc.tbd, which every library and program links against
# (ADR-270). A name in one and not in another is a failure.
#
# Usage: Tools/ci/objc-exports.sh [--build-dir DIR] [--archs "a b"]
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
build_dir=${BUILD_DIR:-$root/build}
archs=(x86_64-graphyx arm64-graphyx)

while [ "$#" -gt 0 ]; do
    case $1 in
    --build-dir) build_dir=$2; shift 2 ;;
    --archs) read -r -a archs <<<"$2"; shift 2 ;;
    *)
        echo "usage: Tools/ci/objc-exports.sh [--build-dir DIR] [--archs \"a b\"]" >&2
        exit 2
        ;;
    esac
done

nm_bin=${LLVM_NM:-$(command -v llvm-nm || true)}
[ -n "$nm_bin" ] || {
    echo "error: llvm-nm not found; set LLVM_NM" >&2
    exit 1
}
spec=$root/Docs/spec/libobjc-exports.md
stub=$root/Manifests/objc4/libobjc.tbd

work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
failed=0

# listed <arch>: the names of the spec's lists for the target.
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

# stubbed <arch>: the names the stub gives the target.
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

# same <what> <expected> <found>: a failure for each name in only one of them.
same() {
    local side text symbol
    for side in 13 23; do
        text="missing from $1"
        [ "$side" = 23 ] || text="in $1, not in the list of $spec"
        while IFS= read -r symbol; do
            failed=1
            echo "error: $text: $symbol" >&2
        done < <(LC_ALL=C comm "-$side" "$2" "$3")
    done
}

for target in "${archs[@]}"; do
    arch=${target%%-*}
    listed "$arch" | LC_ALL=C sort >"$work/listed"
    [ -s "$work/listed" ] || {
        echo "error: $spec lists nothing for $arch" >&2
        exit 1
    }
    while IFS= read -r name; do
        failed=1
        echo "error: $arch: listed twice: $name" >&2
    done < <(uniq -d "$work/listed")
    # $ld$ names are instructions to a linker, not symbols.
    "$nm_bin" -gUj "$build_dir/$target/objc4/libobjc.A.dylib" >"$work/all"
    while IFS= read -r name; do
        [[ $name == "\$ld\$"* ]] || printf '%s\n' "$name"
    done <"$work/all" | LC_ALL=C sort -u >"$work/library"
    stubbed "$arch" | LC_ALL=C sort -u >"$work/stub"
    same "$arch libobjc.A.dylib" "$work/listed" "$work/library"
    same "the stub for $arch" "$work/listed" "$work/stub"
    echo "libobjc $arch: $(wc -l <"$work/library") exports, $(wc -l <"$work/listed") listed, $(wc -l <"$work/stub") in the stub"
done
exit "$failed"
