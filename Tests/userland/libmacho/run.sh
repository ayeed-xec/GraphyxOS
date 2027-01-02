#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds libmacho for x86_64 and arm64 and, for each, checks that
# libmacho.dylib:
#
#   1. has our identity: LC_ID_DYLIB /usr/lib/system/libmacho.dylib,
#      current version 1040.0.0, compatibility version 1.0.0, umbrella System;
#   2. links Libc;
#   3. passes forge check-links;
#   4. exports exactly the symbols in Docs/spec/libmacho-exports.md;
#   5. exports the architecture table, swap and section lookup API.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
tests=$(cd "$tests" && pwd -P)
out=$(mktemp -d "$tests/libmacho.XXXXXX")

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
        head -n 30 "$out/check.log" >&2
    fi
}

identity() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'name /usr/lib/system/libmacho.dylib ' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'current version 1040.0.0' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'compatibility version 1.0.0' &&
        grep -A3 'cmd LC_SUB_FRAMEWORK' <<<"$headers" | grep -q 'umbrella System '
}

links_deps() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
        grep -q 'name /usr/lib/system/libsystem_c.dylib '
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

expected_exports() {
    local spec=$1 arch=$2 line pre mk rest tok i inbody=0 grp='' oldifs=''
    local -A both=() only=()
    local -a parts=()
    while IFS= read -r line; do
        if [ "$inbody" = 0 ]; then
            if [[ $line == '## Exports'* ]]; then inbody=1; fi
            continue
        fi
        if [[ $line == '## Gaps'* ]]; then break; fi
        if [ -z "$grp" ]; then
            if [[ $line =~ ^x86_64\ only: ]]; then grp=x86_64; fi
            if [[ $line =~ ^arm64\ only: ]]; then grp=arm64; fi
            if [[ $line =~ ^Both\ targets: ]]; then grp=both; fi
            continue
        fi
        if [[ $line != *'`'* ]]; then continue; fi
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
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libmacho >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libmacho: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/libmacho/libmacho.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links Libc" links_deps "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libmacho
    check "$arch: export list matches Docs/spec/libmacho-exports.md" \
        export_list "$root/Docs/spec/libmacho-exports.md" "$arch" "$dylib"
    check "$arch: arch, swap and section exports" exports "$dylib" \
        _NXGetLocalArchInfo _NXGetArchInfoFromName _NXGetArchInfoFromCpuType \
        _NXFindBestFatArch _NXCombineCpuSubtypes _swap_mach_header_64 \
        _swap_fat_arch _swap_nlist _getsectbynamefromheader_64 \
        _getsectiondata _getsegmentdata _get_etext _get_edata _get_end
done

host_lookup() {
    local cc=clang
    "$cc" -std=gnu11 -w -I "$root/Tests/userland/libmacho/hostinc" \
        -I "$root/Libraries/libmacho/include" \
        -o "$out/host_sect" "$root/Tests/userland/libmacho/host_sect.c" \
        "$root/Libraries/libmacho/src/sect.c" &&
        "$out/host_sect" "$@"
}
check "host section lookup on the built Mach-O files" host_lookup \
    "$out/x86_64-graphyx/libmacho/libmacho.dylib" \
    "$out/arm64-graphyx/libmacho/libmacho.dylib"

echo "libmacho: $passed passed, $failed failed"
