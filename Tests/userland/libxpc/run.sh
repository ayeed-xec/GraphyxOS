#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the libxpc component for x86_64 and arm64 and, for each, checks that
# libxpc.dylib:
#
#   1. has install name /usr/lib/system/libxpc.dylib, current version
#      3102.120.13, compatibility version 1.0.0 and umbrella System
#      (MH_DYLIB);
#   2. loads exactly the nine declared sibling dylibs and no other;
#   3. passes forge check-links: every undefined symbol is exported by a declared
#      dependency;
#   4. exports exactly the symbols in Docs/spec/libxpc-exports.md for both
#      targets;
#   5. exports the named core XPC entry points;
#   6. syntax-checks the public xpc headers against the staged sysroot.
#
# Each forge invocation writes into a fresh directory under
# ${BUILD_DIR:-$root/build}/tests (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "libxpc: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libxpc.XXXXXX")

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
        grep -q 'name /usr/lib/system/libxpc.dylib ' <<<"$dylib_id" &&
        grep -q 'current version 3102.120.13' <<<"$headers" &&
        grep -q 'compatibility version 1.0.0' <<<"$headers" &&
        umbrella=$(grep -A5 'cmd LC_SUB_FRAMEWORK' <<<"$headers") &&
        grep -q 'umbrella System ' <<<"$umbrella"
}

links_siblings() {
    local headers want got
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    want=$(printf '%s\n' \
        /usr/lib/system/libcompiler_rt.dylib \
        /usr/lib/system/libdispatch.dylib \
        /usr/lib/system/libdyld.dylib \
        /usr/lib/system/libsystem_blocks.dylib \
        /usr/lib/system/libsystem_c.dylib \
        /usr/lib/system/libsystem_kernel.dylib \
        /usr/lib/system/libsystem_malloc.dylib \
        /usr/lib/system/libsystem_platform.dylib \
        /usr/lib/system/libsystem_pthread.dylib)
    got=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers" |
        while IFS= read -r line; do
            read -r key name _ <<<"$line" || continue
            if [ "$key" = name ]; then
                printf '%s\n' "$name"
            fi
        done | sort)
    [ "$got" = "$want" ]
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

# headers_probe <arch> <build-dir>: syntax-checks the staged public xpc
# headers for the target.
headers_probe() {
    local arch=$1 sysroot=$2/sysroot dir probe=$out/probe.c
    local -a flags=(--target="$arch-graphyx-macosx26.5" -nostdlibinc -fblocks -std=gnu11)
    for dir in "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
        [ -d "$dir/usr/local/include" ] && flags+=(-isystem "$dir/usr/local/include")
    done
    cat > "$probe" <<'EOF'
#include <xpc/xpc.h>
#include <xpc/connection.h>
#include <xpc/endpoint.h>

void probe(void)
{
    xpc_object_t dict = xpc_dictionary_create(NULL, NULL, 0);
    xpc_connection_t conn = xpc_connection_create_from_endpoint(NULL);
    xpc_endpoint_t ep = xpc_endpoint_create(conn);
    xpc_dictionary_set_string(dict, "k", xpc_string_create("v"));
    xpc_dictionary_set_value(dict, "ep", ep);
    xpc_connection_set_event_handler(conn, ^(xpc_object_t event) {
        (void)xpc_get_type(event);
        (void)xpc_copy_description(event);
    });
    xpc_release(dict);
}
EOF
    clang "${flags[@]}" -fsyntax-only "$probe"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libxpc >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libxpc: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    dylib=$out/$arch-graphyx/libxpc/libxpc.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links exactly the declared siblings" links_siblings "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libxpc
    check "$arch: export list matches Docs/spec/libxpc-exports.md" \
        export_list "$root/Docs/spec/libxpc-exports.md" "$arch" "$dylib"
    check "$arch: core exports" exports "$dylib" \
        __xpc_type_null __xpc_type_dictionary __xpc_type_array \
        __xpc_type_error __xpc_type_connection __xpc_type_endpoint \
        __xpc_error_key_description __xpc_error_connection_invalid \
        _bootstrap_parent _bootstrap_look_up2 _bootstrap_check_in _bootstrap_strerror \
        _vproc_swap_integer __vprocmgr_detach_from_console _xpc_create_from_plist _xpc_pipe_create _xpc_pipe_routine \
        _xpc_connection_create_mach_service __libxpc_initializer _xpc_atfork_child \
        _xpc_retain _xpc_release _xpc_get_type _xpc_equal \
        _xpc_copy _xpc_copy_description _xpc_hash \
        _xpc_int64_create _xpc_uint64_create _xpc_double_create \
        _xpc_bool_create _xpc_data_create _xpc_string_create \
        _xpc_uuid_create _xpc_date_create _xpc_null_create \
        _xpc_array_create _xpc_array_append_value _xpc_array_get_value \
        _xpc_array_get_count _xpc_array_apply \
        _xpc_dictionary_create _xpc_dictionary_set_value \
        _xpc_dictionary_get_value _xpc_dictionary_get_count \
        _xpc_dictionary_apply _xpc_dictionary_set_string \
        _xpc_dictionary_get_string _xpc_dictionary_set_int64 \
        _xpc_dictionary_get_int64 _xpc_dictionary_create_reply \
        _xpc_connection_create_from_endpoint _xpc_connection_resume \
        _xpc_connection_suspend _xpc_connection_activate \
        _xpc_connection_cancel _xpc_connection_send_message \
        _xpc_connection_send_message_with_reply \
        _xpc_connection_send_message_with_reply_sync \
        _xpc_connection_send_barrier _xpc_connection_set_event_handler \
        _xpc_connection_set_target_queue _xpc_connection_get_pid \
        _xpc_connection_get_name _xpc_connection_set_context \
        _xpc_connection_get_context _xpc_connection_set_finalizer_f \
        _xpc_connection_copy_invalidation_reason \
        _xpc_endpoint_create _xpc_main
    check "$arch: public xpc headers probe" headers_probe "$arch" "$out/$arch-graphyx"
done

echo "libxpc: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
