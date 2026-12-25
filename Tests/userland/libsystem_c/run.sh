#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the Libc component for x86_64 and arm64 and, for each, checks that
# libsystem_c.dylib:
#
#   1. has install name /usr/lib/system/libsystem_c.dylib, version 1752.120.2,
#      umbrella System;
#   2. links the declared siblings (libsystem_kernel, libsystem_platform,
#      libsystem_pthread, libsystem_malloc, libsystem_blocks) and libcorecrypto;
#   3. passes forge check-links: every undefined symbol is exported by a declared
#      dependency or named in the known-gap list;
#   4. exports exactly the symbols in Docs/spec/libsystem_c-exports.md for both
#      targets and the target's own paragraph;
#   5. exports the named core C library entry points;
#   6. compiles, without linking, Libc's self-contained test programs.
#
# Builds into a new directory under tests/ in BUILD_DIR and deletes nothing
# (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "libsystem_c: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libsystem_c.XXXXXX")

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
    local headers dylib_id umbrella
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    dylib_id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers") &&
        grep -q 'name /usr/lib/system/libsystem_c.dylib ' <<<"$dylib_id" &&
        grep -q 'current version 1752.120.2' <<<"$headers" &&
        grep -q 'compatibility version 1.0.0' <<<"$headers" &&
        umbrella=$(grep -A5 'cmd LC_SUB_FRAMEWORK' <<<"$headers") &&
        grep -q 'umbrella System ' <<<"$umbrella"
}

links_lower() {
    local headers load
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    for lib in libsystem_kernel libsystem_platform libsystem_pthread \
        libsystem_malloc libsystem_blocks; do
        load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers") &&
            grep -q "name /usr/lib/system/$lib.dylib " <<<"$load" || return 1
    done &&
        load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers") &&
        grep -q 'name /usr/lib/libcorecrypto.dylib ' <<<"$load"
}

exports() {
    local dylib=$1 defined symbol
    shift
    defined=$(llvm-nm -gUj "$dylib")
    for symbol in "$@"; do
        if ! grep -qxF -- "$symbol" <<<"$defined"; then
            echo "missing export: $symbol"
            return 1
        fi
    done
}

# expected_exports <spec> <arch>: the symbols the spec lists for both targets
# plus the arch's own paragraph.
expected_exports() {
    local spec=$1 arch=$2 line pre mk rest tok i inbody=0 grp='' oldifs=''
    local -A both=() only=()
    local -a parts=()
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
            '## Gap'*) break ;;
            '## '*)
                inbody=1
                if [[ $line == *'(both targets)'* ]]; then grp=both; fi
                continue
                ;;
        esac
        if [ "$inbody" = 0 ] || [ -z "$line" ]; then continue; fi
        rest=$line
        while [ -n "$rest" ]; do
            if [[ $rest =~ ^(.*)x86_64\ only:(.*)$ ]]; then
                pre=${BASH_REMATCH[1]} mk=x86_64 rest=${BASH_REMATCH[2]}
            elif [[ $rest =~ ^(.*)arm64\ only:(.*)$ ]]; then
                pre=${BASH_REMATCH[1]} mk=arm64 rest=${BASH_REMATCH[2]}
            elif [[ $rest =~ ^(.*)Both\ targets:(.*)$ ]]; then
                pre=${BASH_REMATCH[1]} mk=both rest=${BASH_REMATCH[2]}
            else
                pre=$rest; mk=''; rest=''
            fi
            oldifs=$IFS
            IFS='`' read -r -a parts <<< "$pre"
            IFS=$oldifs
            for ((i = 1; i < ${#parts[@]}; i += 2)); do
                tok=${parts[i]}
                [[ $tok == _* || $tok == \$* || $tok == mcount ]] || continue
                if [ "$grp" = both ]; then both[$tok]=1
                elif [ "$grp" = "$arch" ]; then only[$tok]=1
                fi
            done
            if [ -n "$mk" ]; then grp=$mk; fi
        done
    done < "$spec"
    printf '%s\n' "${!both[@]}" "${!only[@]}" | sort -u
}

export_list() {
    diff -u <(expected_exports "$1" "$2") <(llvm-nm -gUj "$3" | sort -u)
}

# compile_only <arch> <build-dir>: syntax-checks the self-contained Libc tests
# against the headers staged in that target's sysroot. Tests that need
# AppleInternal's darwintest/atf frameworks or xpc headers are not in the tree.
compile_only() {
    local arch=$1 sysroot=$2/sysroot dir
    local -a flags=(--target="$arch-graphyx-macosx26.5" -nostdlibinc -fblocks
        -DDARWINTEST -std=gnu11)
    for dir in "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
        [ -d "$dir/usr/local/include" ] && flags+=(-isystem "$dir/usr/local/include")
    done
    [ -d "$sysroot/xnu-headers/System/Library/Frameworks" ] &&
        flags+=(-iframework "$sysroot/xnu-headers/System/Library/Frameworks")
    [ -d "$sysroot/xnu-headers/System/Library/Frameworks/System.framework/PrivateHeaders" ] &&
        flags+=(-isystem "$sysroot/xnu-headers/System/Library/Frameworks/System.framework/PrivateHeaders")

    local file
    for file in tests/fortify_source/fortify_source.c tests/regex/testregex.c \
        tests/subsystem_test_helper.c tests/thread_stack_pcs_helper.c; do
        clang "${flags[@]}" -fsyntax-only "$root/Libraries/Libc/$file" || {
            echo "compile-only failed: $file"
            return 1
        }
    done
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" Libc >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libsystem_c: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    dylib=$out/$arch-graphyx/Libc/libsystem_c.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links libsystem_kernel, libsystem_platform, libsystem_pthread, libsystem_malloc, libsystem_blocks and libcorecrypto" \
        links_lower "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" Libc
    check "$arch: export list matches Docs/spec/libsystem_c-exports.md" \
        export_list "$root/Docs/spec/libsystem_c-exports.md" "$arch" "$dylib"
    check "$arch: core exports" exports "$dylib" \
        _printf _strcat _strdup _qsort _arc4random _fopen _fork _regexec \
        _wcscoll _opendir
    check "$arch: compile-only Libc tests" compile_only "$arch" "$out/$arch-graphyx"
done

echo "libsystem_c: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
