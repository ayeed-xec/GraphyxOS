#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the libsystem_notify component for x86_64 and arm64 and, for each,
# checks that libsystem_notify.dylib:
#
#   1. has Apple's identity: LC_ID_DYLIB /usr/lib/system/libsystem_notify.dylib,
#      current version 348.120.4, compatibility version 1.0.0, and
#      LC_SUB_FRAMEWORK naming its umbrella, System;
#   2. links the libSystem libraries it calls (libsystem_platform,
#      libsystem_pthread, libsystem_malloc, libsystem_c, libsystem_kernel,
#      libsystem_blocks, libdispatch, libxpc);
#   3. passes forge check-links: every undefined symbol is exported by a declared
#      dependency or listed as a known gap (ADR-111);
#   4. exports exactly the symbols in Docs/spec/libsystem_notify-exports.md
#      (ADR-138), so the hidden notifyd-side helpers stay private;
#   5. exports the public notify.h client entry points.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libsystem_notify.XXXXXX")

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
    grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'name /usr/lib/system/libsystem_notify.dylib ' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'current version 348.120.4' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'compatibility version 1.0.0' &&
        grep -A3 'cmd LC_SUB_FRAMEWORK' <<<"$headers" | grep -q 'umbrella System '
}

links_deps() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    for lib in libsystem_platform libsystem_pthread libsystem_malloc libsystem_c \
        libsystem_kernel libsystem_blocks libdispatch libxpc; do
        grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
            grep -q "name /usr/lib/system/$lib.dylib "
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

# expected_exports <spec> <arch>: the dylib exports exactly the symbols the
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
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libsystem_notify >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libsystem_notify: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/libsystem_notify/libsystem_notify.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links libSystem dependencies" links_deps "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libsystem_notify
    check "$arch: export list matches Docs/spec/libsystem_notify-exports.md" \
        export_list "$root/Docs/spec/libsystem_notify-exports.md" "$arch" "$dylib"
    check "$arch: public notify.h exports" exports "$dylib" \
        _notify_post _notify_register_dispatch _notify_register_check \
        _notify_register_signal _notify_register_mach_port \
        _notify_register_file_descriptor _notify_check _notify_cancel \
        _notify_suspend _notify_resume _notify_set_state _notify_get_state \
        _notify_is_valid_token
done

echo "libsystem_notify: $passed passed, $failed failed"
