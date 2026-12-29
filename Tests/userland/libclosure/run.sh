#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the libclosure component for x86_64 and arm64 and, for each, checks
# that libsystem_blocks.dylib:
#
#   1. has Apple's identity: LC_ID_DYLIB /usr/lib/system/libsystem_blocks.dylib,
#      current version 96.0.0, compatibility version 1.0.0, and LC_SUB_FRAMEWORK
#      naming its umbrella, System;
#   2. links libsystem_platform, libsystem_malloc and libcompiler_rt, and libobjc
#      upward (ADR-270);
#   3. passes forge check-links: every undefined symbol is exported by a declared
#      dependency;
#   4. exports the Blocks runtime, the byref helpers, and the six block classes
#      of data.m;
#   5. gives each class the name the compiler emits as a block's isa, at the
#      same address (Blocks.alias).
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libclosure.XXXXXX")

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
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'name /usr/lib/system/libsystem_blocks.dylib ' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'current version 96.0.0' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'compatibility version 1.0.0' &&
        grep -A3 'cmd LC_SUB_FRAMEWORK' <<<"$headers" | grep -q 'umbrella System '
}

links_deps() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    for lib in libsystem_platform libsystem_malloc libcompiler_rt; do
        grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
            grep -q "name /usr/lib/system/$lib.dylib " || return 1
    done
    grep -A3 'cmd LC_LOAD_UPWARD_DYLIB' <<<"$headers" |
        grep -q 'name /usr/lib/libobjc.A.dylib '
}

# address <dylib> <symbol>
address() {
    local value name
    while read -r value _ name; do
        if [ "$name" = "$2" ]; then echo "$value"; fi
    done < <(llvm-nm -g "$1")
}

isa_names() {
    local kind class isa
    for kind in Stack Malloc Auto Finalizing Global; do
        class=$(address "$1" "_OBJC_CLASS_\$___NS${kind}Block__")
        isa=$(address "$1" "__NSConcrete${kind}Block")
        if [ -z "$class" ] || [ "$class" != "$isa" ]; then
            echo "__NSConcrete${kind}Block is at '$isa', its class at '$class'"
            return 1
        fi
    done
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

# export_list <spec> <arch> <dylib>: the dylib exports exactly the symbols the
# spec lists for both targets plus its x86_64-only or arm64-only paragraph.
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
                [[ $tok == _* ]] || continue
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

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libclosure >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libclosure: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    dylib=$out/$arch-graphyx/libclosure/libsystem_blocks.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links libsystem_platform, libsystem_malloc, libcompiler_rt and libobjc" links_deps "$dylib"
    check "$arch: a block's isa is its class" isa_names "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libclosure
    check "$arch: export list matches Docs/spec/libsystem_blocks-exports.md" \
        export_list "$root/Docs/spec/libsystem_blocks-exports.md" "$arch" "$dylib"
    check "$arch: Blocks runtime and block class exports" exports "$dylib" \
        __Block_copy __Block_release __Block_object_assign __Block_object_dispose \
        __Block_use_RR2 __Block_layout \
        __NSConcreteStackBlock __NSConcreteMallocBlock __NSConcreteAutoBlock \
        __NSConcreteFinalizingBlock __NSConcreteGlobalBlock \
        __NSConcreteWeakBlockVariable
done

echo "libclosure: $passed passed, $failed failed"
