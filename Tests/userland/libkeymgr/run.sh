#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "libkeymgr: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libkeymgr.XXXXXX")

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
        grep -q 'name /usr/lib/system/libkeymgr.dylib ' <<<"$dylib_id" &&
        grep -q 'current version 31.0.0' <<<"$dylib_id" &&
        grep -q 'compatibility version 1.0.0' <<<"$dylib_id" &&
        umbrella=$(grep -A5 'cmd LC_SUB_FRAMEWORK' <<<"$headers") &&
        grep -q 'umbrella System ' <<<"$umbrella"
}

links_lower() {
    local headers load count lib
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers") || return 1
    count=$(grep -c 'cmd LC_LOAD_DYLIB' <<<"$headers") &&
        [ "$count" -eq 5 ] || return 1
    for lib in libsystem_kernel libsystem_platform libsystem_pthread \
        libsystem_malloc libsystem_c; do
        grep -q "name /usr/lib/system/$lib.dylib " <<<"$load" || return 1
    done
}

once_slot() {
    local undefined
    undefined=$(llvm-nm -uj "$1") || return 1
    grep -qx '__os_alloc_once' <<<"$undefined" &&
        grep -qx '__os_alloc_once_table' <<<"$undefined"
}

expected_exports() {
    local spec=$1 arch=$2 line pre mk rest tok i inbody=0 grp='' oldifs=''
    local -A both=() only=()
    local -a parts=()
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
            '## Gap'*) break ;;
            '## '*)
                inbody=1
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
                [[ $tok == _* || $tok == \$* ]] || continue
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
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libkeymgr >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libkeymgr: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/libkeymgr/libkeymgr.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links only the five declared siblings" links_lower "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libkeymgr
    check "$arch: globals come from the alloc-once slot" once_slot "$dylib"
    check "$arch: export list matches Docs/spec/libkeymgr-exports.md" \
        export_list "$root/Docs/spec/libkeymgr-exports.md" "$arch" "$dylib"
done

echo "libkeymgr: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
