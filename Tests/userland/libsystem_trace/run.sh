#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Runs the host behaviour harness over Libraries/libsystem_trace/src,
# then builds the libsystem_trace component for x86_64 and arm64 and, for
# each, checks that libsystem_trace.dylib:
#
#   1. has our identity: LC_ID_DYLIB /usr/lib/system/libsystem_trace.dylib,
#      current version 1861.120.4, compatibility version 1.0.0, umbrella System;
#   2. links the libSystem libraries it calls (libsystem_platform, Libc);
#   3. passes forge check-links (ADR-110);
#   4. exports exactly the symbols in Docs/spec/libsystem_trace-exports.md;
#   5. exports the os/log.h, os/log_private.h and os/signpost.h entry points.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libsystem_trace.XXXXXX")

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

host_harness() {
    mkdir -p "$out/hostinc"
    : > "$out/hostinc/Availability.h"
    clang -std=gnu11 -O1 -Wall -Wextra -pthread \
        -I "$root/Libraries/libsystem_trace/include" -I "$root/Libraries/libsystem_trace/src" -I "$out/hostinc" \
        "-D__osloglike(a,b)=" \
        -o "$out/harness" \
        "$here/harness.c" "$here/signposts.c" "$here/log_object.c" \
        "$root/Libraries/libsystem_trace/src/trace.c" \
        "$root/Libraries/libsystem_trace/src/signpost.c" &&
        "$out/harness"
}

identity() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'name /usr/lib/system/libsystem_trace.dylib ' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'current version 1861.120.4' &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'compatibility version 1.0.0' &&
        grep -A3 'cmd LC_SUB_FRAMEWORK' <<<"$headers" | grep -q 'umbrella System '
}

links_deps() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
        grep -q 'name /usr/lib/system/libsystem_platform.dylib ' &&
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

check "host behaviour harness" host_harness

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libsystem_trace >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libsystem_trace: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/libsystem_trace/libsystem_trace.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links libSystem dependencies" links_deps "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libsystem_trace
    check "$arch: export list matches Docs/spec/libsystem_trace-exports.md" \
        export_list "$root/Docs/spec/libsystem_trace-exports.md" "$arch" "$dylib"
    check "$arch: logging entry points" exports "$dylib" \
        "_OBJC_CLASS_\$_OS_os_log" __os_log_default _os_log_create _os_log_type_enabled __os_log_internal \
        _os_log_send_and_compose _os_log_pack_send_and_compose \
        _os_log_shim_enabled _os_log_with_args_4syslog \
        _os_signpost_enabled _os_signpost_id_generate _os_signpost_id_make_with_pointer \
        __os_signpost_emit_with_name_impl
done

echo "libsystem_trace: $passed passed, $failed failed"
