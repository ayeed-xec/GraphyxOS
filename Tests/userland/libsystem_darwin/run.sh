#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Runs version.c, the host test of our system_version.c, then builds
# libsystem_darwin for x86_64 and arm64 and, for each, checks that
# libsystem_darwin.dylib:
#
#   1. has our identity: LC_ID_DYLIB /usr/lib/system/libsystem_darwin.dylib,
#      current version 1.0.0, compatibility version 1.0.0, umbrella System;
#   2. links the libSystem libraries it calls (Libc, libsystem_trace,
#      libunwind);
#   3. passes forge check-links;
#   4. exports exactly the symbols in Docs/spec/libsystem_darwin-exports.md;
#   5. exports the variant predicates, boot-argument parsers, *_np helpers and
#      the system version.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
tests=$(cd "$tests" && pwd -P)
out=$(mktemp -d "$tests/libsystem_darwin.XXXXXX")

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
    grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'name /usr/lib/system/libsystem_darwin.dylib ' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'current version 1.0.0' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'compatibility version 1.0.0' &&
        grep -A3 'cmd LC_SUB_FRAMEWORK' <<<"$headers" | grep -q 'umbrella System '
}

links_deps() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
        grep -q 'name /usr/lib/system/libsystem_c.dylib ' &&
        grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
            grep -q 'name /usr/lib/system/libsystem_trace.dylib ' &&
        grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
            grep -q 'name /usr/lib/system/libunwind.dylib '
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

version_on_host() {
    clang -std=gnu11 -O1 -Wall -Wextra -Werror -I "$here/include" -o "$out/version" \
        "$here/version.c" "$root/Manifests/libsystem_darwin/src/system_version.c" &&
        "$out/version"
}

check "system_version.c on the build host" version_on_host

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libsystem_darwin >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libsystem_darwin: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/libsystem_darwin/libsystem_darwin.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links libSystem dependencies" links_deps "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libsystem_darwin
    check "$arch: export list matches Docs/spec/libsystem_darwin-exports.md" \
        export_list "$root/Docs/spec/libsystem_darwin-exports.md" "$arch" "$dylib"
    check "$arch: variant, boot-arg and helper exports" exports "$dylib" \
        _os_variant_has_internal_diagnostics _os_variant_is_basesystem \
        _os_variant_allows_internal_security_policies _os_variant_copy_description \
        _os_parse_boot_arg_int _os_parse_boot_arg_string \
        _os_enumerate_boot_args _dirstat_np _err_np _memdup_np _os_assert_mach \
        _os_system_version_get_current_version
done

echo "libsystem_darwin: $passed passed, $failed failed"
