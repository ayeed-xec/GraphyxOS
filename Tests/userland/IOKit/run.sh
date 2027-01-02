#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds IOKit.framework for x86_64 and arm64 and, for each, checks that the framework:
#
#   1. is an MH_DYLIB with install name
#      /System/Library/Frameworks/IOKit.framework/Versions/A/IOKit, current version 275.0.0
#      and compatibility version 1.0.0;
#   2. links CoreFoundation and libSystem.B, and nothing else;
#   3. links completely: CoreFoundation or a staged system library exports every undefined symbol;
#   4. exports exactly the symbols in Docs/spec/IOKit-exports.md;
#   5. has headers that probe.c compiles against, those of the driver families among them;
#   6. links probe.c, a program that uses the registry, notifications and a connection.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new directory
# under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "IOKit: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/IOKit.XXXXXX")

passed=0
failed=0
check() {
    local what=$1
    shift
    if "$@" >"$out/check.log" 2>&1; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAIL: $what" >&2
        head -n 20 "$out/check.log" >&2
    fi
}

identity() {
    local headers dylib_id mh ftype
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    dylib_id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers") || return 1
    mh=$(grep -m1 '^MH_MAGIC' <<<"$headers") || return 1
    read -r _ _ _ _ ftype _ <<<"$mh"
    [ "$ftype" = DYLIB ] &&
        grep -q 'name /System/Library/Frameworks/IOKit.framework/Versions/A/IOKit ' <<<"$dylib_id" &&
        grep -q 'current version 275.0.0' <<<"$dylib_id" &&
        grep -q 'compatibility version 1.0.0' <<<"$dylib_id"
}

loads() {
    diff <(printf '%s\n' /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation \
        /usr/lib/libSystem.B.dylib) \
        <(llvm-objdump --macho --dylibs-used "$1" | while read -r name _; do
            case $name in
                *IOKit | *IOKit:) ;;
                *) printf '%s\n' "$name" ;;
            esac
        done | LC_ALL=C sort)
}

links_completely() {
    local dylib=$1 build=$2 exports missing f
    exports=$(
        for f in "$build"/sysroot/*/usr/lib/*.dylib "$build"/sysroot/*/usr/lib/system/*.dylib \
            "$build/CoreFoundation/CoreFoundation.framework/Versions/A/CoreFoundation"; do
            [ -f "$f" ] && llvm-nm -gUj "$f" 2>/dev/null
        done
    ) || return 1
    missing=$(comm -23 <(llvm-nm -uj "$dylib" | LC_ALL=C sort -u) <(LC_ALL=C sort -u <<<"$exports"))
    printf '%s' "$missing"
    [ -z "$missing" ]
}

# The names below "## Exports", and for arm64 those below "## Exports of arm64 alone".
expected_exports() {
    local line on=0
    while IFS= read -r line; do
        case $line in
            '## Exports' | "## Exports of $1 alone") on=1 && continue ;;
            '## '*) on=0 ;;
        esac
        [ "$on" = 1 ] || continue
        # The backtick is the list's own text.
        # shellcheck disable=SC2016
        while [[ $line =~ '`'([_\$][A-Za-z0-9_\$.]+)'`' ]]; do
            printf '%s\n' "${BASH_REMATCH[1]}"
            line=${line#*"${BASH_REMATCH[0]}"}
        done
    done <"$root/Docs/spec/IOKit-exports.md" | LC_ALL=C sort -u
}
export_list() {
    diff -u <(expected_exports "$1") <(llvm-nm -gUj "$2" | LC_ALL=C sort -u)
}

# target_flags <arch> <build-dir>: sets flags for a program of the target.
target_flags() {
    local sysroot=$2/sysroot dir
    flags=(--target="$1-graphyx-macosx26.5" -nostdlibinc -isysroot "$sysroot" -fblocks
        -fconstant-cfstrings -std=gnu11 -Wall -Werror)
    # The headers first: clang looks no further than the first folder that has
    # a framework of the name, and the library's own has only the library.
    for dir in "$sysroot"/*-headers "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
    done
    # One IOKit.framework of all families' headers, as a system has it.
    flags+=(-F "$out/$1-frameworks")
    for dir in "$sysroot"/*-headers "$sysroot"/*; do
        [ -d "$dir/System/Library/Frameworks" ] && flags+=(-F "$dir/System/Library/Frameworks")
    done
    return 0
}

# merge_headers <arch> <build-dir>
merge_headers() {
    local dir
    mkdir -p "$out/$1-frameworks/IOKit.framework"
    for dir in "$2"/sysroot/*-headers/System/Library/Frameworks/IOKit.framework; do
        [ -d "$dir" ] && cp -R "$dir/." "$out/$1-frameworks/IOKit.framework/"
    done
    return 0
}

compiles() {
    local -a flags=()
    target_flags "$1" "$2"
    clang "${flags[@]}" -Os -c "$here/probe.c" -o "$out/probe-$1.o"
}

links() {
    local arch=$1 build=$2 load
    ld64.lld -arch "$arch" -platform_version macos 26.5 26.5 -fixup_chains -o "$out/probe-$arch" \
        "$out/probe-$arch.o" "$build/IOKit/IOKit.framework/Versions/A/IOKit" \
        "$build/CoreFoundation/CoreFoundation.framework/Versions/A/CoreFoundation" \
        "$build/libSystem/libSystem.B.dylib" -L "$build/sysroot/reexports" || return 1
    load=$(llvm-objdump --macho --dylibs-used "$out/probe-$arch") || return 1
    grep -q '/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit (compatibility version 1.0.0, current version 275.0.0)' <<<"$load"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" IOKit IONetworkingFamily-headers \
        IOStorageFamily-headers IOSerialFamily-headers IOUSBFamily-headers >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "IOKit: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    build=$out/$arch-graphyx
    dylib=$build/IOKit/IOKit.framework/Versions/A/IOKit
    merge_headers "$arch" "$build"
    check "$arch: identity" identity "$dylib"
    check "$arch: links CoreFoundation and libSystem alone" loads "$dylib"
    check "$arch: links completely" links_completely "$dylib" "$build"
    check "$arch: exports match Docs/spec/IOKit-exports.md" export_list "$arch" "$dylib"
    check "$arch: a program compiles with the headers" compiles "$arch" "$build"
    check "$arch: and links with the framework" links "$arch" "$build"
done

echo "IOKit: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
