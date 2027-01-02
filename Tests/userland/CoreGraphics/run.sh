#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds CoreGraphics.framework for x86_64 and arm64 and, for each, checks that the framework:
#
#   1. is an MH_DYLIB with the install name and the versions of macOS 26.5's;
#   2. links CoreFoundation and libSystem and nothing else;
#   3. links completely: a dylib of the staged sysroot exports every undefined symbol;
#   4. exports exactly the names of Docs/spec/CoreGraphics-exports.md for the phases that are
#      implemented (ADR-900);
#   5. has headers that compile from the staged framework directory, the private one too.
#
# Each forge invocation writes into a fresh directory under ${BUILD_DIR:-$root/build}/tests
# (AGENTS.md).

set -euo pipefail

# The phases of Docs/design/COREGRAPHICS.md that the framework has.
phases="1 2 3"

if [ -z "${FORGE:-}" ]; then
    echo "CoreGraphics: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/CoreGraphics.XXXXXX")
install_name=/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics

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
    local headers id
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers") || return 1
    printf '%s\n' "$id"
    grep -q "name $install_name " <<<"$id" &&
        grep -q 'current version 1965.6.3' <<<"$id" &&
        grep -q 'compatibility version 64.0.0' <<<"$id"
}

loads() {
    local headers word value kind=""
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    diff - <(
        while read -r word value _; do
            case $word in
            cmd) kind=$value ;;
            name)
                case $kind in
                LC_LOAD_*DYLIB | LC_REEXPORT_DYLIB | LC_LAZY_LOAD_DYLIB) echo "$kind $value" ;;
                esac
                ;;
            esac
        done <<<"$headers" | LC_ALL=C sort
    ) <<'EOF'
LC_LOAD_DYLIB /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation
LC_LOAD_DYLIB /usr/lib/libSystem.B.dylib
EOF
}

links_completely() {
    local dylib=$1 sysroot=$2/sysroot imports exports missing
    imports=$(llvm-nm -uj "$dylib" | LC_ALL=C sort -u) || return 1
    exports=$(
        for f in "$sysroot"/*/usr/lib/*.dylib "$sysroot"/*/usr/lib/system/*.dylib \
            "$2"/CoreFoundation/CoreFoundation.framework/Versions/A/CoreFoundation; do
            if [ -f "$f" ]; then
                llvm-nm -gUj "$f" 2>/dev/null || true
            fi
        done
    )
    missing=$(comm -23 <(printf '%s\n' "$imports") <(printf '%s\n' "$exports" | LC_ALL=C sort -u))
    printf '%s' "$missing"
    [ -z "$missing" ]
}

# listed: the names of the implemented phases, one a line, as the linker spells them.
listed() {
    local line on=0 rest pattern
    # The backticks are the list's own text.
    # shellcheck disable=SC2016
    pattern='`(k?CG[A-Za-z0-9_]+)`'
    while IFS= read -r line; do
        case $line in
        '### '*)
            on=0
            case " $phases " in *" ${line##*phase } "*) on=1 ;; esac
            ;;
        *)
            rest=$line
            while [ "$on" -eq 1 ] && [[ $rest =~ $pattern ]]; do
                printf '_%s\n' "${BASH_REMATCH[1]}"
                rest=${rest#*"${BASH_REMATCH[0]}"}
            done
            ;;
        esac
    done <"$root/Docs/spec/CoreGraphics-exports.md" | LC_ALL=C sort -u
}

exports() {
    diff <(listed) <(llvm-nm -gUj "$1" | LC_ALL=C sort -u)
}

headers_probe() {
    local arch=$1 sysroot=$2/sysroot dir probe=$out/probe-$1.c
    local -a flags=(--target="$arch-graphyx-macosx26.5" -nostdlibinc -fblocks -std=gnu11
        -Wall -Wextra -Werror)
    # The headers first: clang looks no further than the first folder that has a framework of the
    # name, and the framework's own has only the library.
    for dir in "$sysroot"/*-headers "$sysroot"/*; do
        if [ -d "$dir/usr/include" ]; then flags+=(-isystem "$dir/usr/include"); fi
        if [ -d "$dir/usr/local/include" ]; then flags+=(-isystem "$dir/usr/local/include"); fi
        if [ -d "$dir/System/Library/Frameworks" ]; then
            flags+=(-F "$dir/System/Library/Frameworks")
        fi
    done
    cat >"$probe" <<'EOF'
#include <CoreGraphics/CoreGraphics.h>
#include <CoreGraphics/private/CGRasterPrivate.h>

CGRasterRef probe(CGContextRef context);
CGRasterRef probe(CGContextRef context)
{
    CGContextFillRect(context, CGRectMake(0, 0, 1, 1));
    return CGRasterCreate();
}
EOF
    clang "${flags[@]}" -fsyntax-only "$probe"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" CoreGraphics >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "CoreGraphics: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/CoreGraphics/CoreGraphics.framework/Versions/A/CoreGraphics
    check "$arch: identity" identity "$dylib"
    check "$arch: loads CoreFoundation and libSystem only" loads "$dylib"
    check "$arch: links completely" links_completely "$dylib" "$out/$arch-graphyx"
    check "$arch: exports match Docs/spec/CoreGraphics-exports.md" exports "$dylib"
    check "$arch: headers compile from the sysroot" headers_probe "$arch" "$out/$arch-graphyx"
done

echo "CoreGraphics: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
