#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the libdispatch component for x86_64 and arm64 and, for each, checks
# that libdispatch.dylib:
#
#   1. has install name /usr/lib/system/libdispatch.dylib, version
#      1542.100.32, compatibility version 1.0.0 and umbrella System
#      (MH_DYLIB);
#   2. links only the declared sibling dylibs (libsystem_platform,
#      libsystem_pthread, libsystem_malloc, libsystem_c, libsystem_kernel,
#      libsystem_blocks, libcompiler_rt, libdyld), and libobjc upward (ADR-270);
#   3. passes forge check-links: every undefined symbol is exported by a declared
#      dependency;
#   4. exports exactly the symbols in Docs/spec/libdispatch-exports.md for both
#      targets and the target's own paragraph;
#   5. exports the named core dispatch, block, data, io and os_workgroup
#      entry points;
#   6. syntax-checks the public dispatch/ and os/ headers against the staged
#      sysroot.
#
# Each forge invocation writes into a fresh directory under
# ${BUILD_DIR:-$root/build}/tests (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "libdispatch: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libdispatch.XXXXXX")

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
        grep -q 'name /usr/lib/system/libdispatch.dylib ' <<<"$dylib_id" &&
        grep -q 'current version 1542.100.32' <<<"$headers" &&
        grep -q 'compatibility version 1.0.0' <<<"$headers" &&
        umbrella=$(grep -A5 'cmd LC_SUB_FRAMEWORK' <<<"$headers") &&
        grep -q 'umbrella System ' <<<"$umbrella"
}

links_lower() {
    local headers load count lib
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers") || return 1
    count=$(grep -c 'cmd LC_LOAD_DYLIB' <<<"$headers") &&
        [ "$count" -eq 8 ] || return 1
    for lib in libsystem_platform libsystem_pthread libsystem_malloc \
        libsystem_c libsystem_kernel libsystem_blocks libdyld; do
        grep -q "name /usr/lib/system/$lib.dylib " <<<"$load" || return 1
    done &&
        grep -q 'name /usr/lib/system/libcompiler_rt.dylib ' <<<"$load" &&
        grep -A3 'cmd LC_LOAD_UPWARD_DYLIB' <<<"$headers" |
        grep -q 'name /usr/lib/libobjc.A.dylib '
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

# headers_probe <arch> <build-dir>: syntax-checks the staged public dispatch
# and os headers for the target.
headers_probe() {
    local arch=$1 build=$2 sysroot=$2/sysroot dir probe=$out/probe.c
    local -a flags=(--target="$arch-graphyx-macosx26.5" -nostdlibinc -fblocks -std=gnu11)
    flags+=(-isystem "$build/libdispatch/gen")
    for dir in "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
        [ -d "$dir/usr/local/include" ] && flags+=(-isystem "$dir/usr/local/include")
    done
    cat > "$probe" <<'EOF'
#include <dispatch/dispatch.h>
#include <dispatch/queue.h>
#include <dispatch/group.h>
#include <dispatch/source.h>
#include <dispatch/semaphore.h>
#include <dispatch/once.h>
#include <dispatch/data.h>
#include <dispatch/io.h>
#include <dispatch/block.h>
#include <os/object.h>
#include <os/workgroup.h>

void probe(void)
{
    dispatch_queue_t q = dispatch_queue_create("probe", NULL);
    dispatch_group_t g = dispatch_group_create();
    dispatch_semaphore_t s = dispatch_semaphore_create(0);
    dispatch_source_t t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
    dispatch_async(q, ^{ dispatch_group_leave(g); });
    dispatch_group_wait(g, DISPATCH_TIME_FOREVER);
    dispatch_semaphore_signal(s);
    dispatch_source_cancel(t);
    dispatch_release(t);
    dispatch_release(s);
    dispatch_release(g);
    dispatch_release(q);
}
EOF
    clang "${flags[@]}" -fsyntax-only "$probe"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libdispatch >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libdispatch: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    dylib=$out/$arch-graphyx/libdispatch/libdispatch.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links only the eight declared siblings and libobjc" links_lower "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libdispatch
    check "$arch: export list matches Docs/spec/libdispatch-exports.md" \
        export_list "$root/Docs/spec/libdispatch-exports.md" "$arch" "$dylib"
    check "$arch: core exports" exports "$dylib" \
        _dispatch_async _dispatch_async_f _dispatch_sync _dispatch_sync_f \
        _dispatch_async_and_wait _dispatch_async_and_wait_f \
        _dispatch_get_global_queue _dispatch_queue_create \
        _dispatch_queue_get_label _dispatch_release _dispatch_retain \
        _dispatch_once _dispatch_once_f _dispatch_semaphore_create \
        _dispatch_semaphore_signal _dispatch_semaphore_wait \
        _dispatch_group_create _dispatch_group_enter _dispatch_group_leave \
        _dispatch_group_wait _dispatch_group_async_f _dispatch_source_create \
        _dispatch_source_set_event_handler_f _dispatch_source_cancel \
        _dispatch_apply _dispatch_apply_f _dispatch_after _dispatch_after_f \
        _dispatch_time _dispatch_walltime \
        _dispatch_queue_attr_make_with_qos_class _dispatch_workloop_create \
        _dispatch_mach_create_f _dispatch_block_create _dispatch_data_create \
        _dispatch_data_create_concat _dispatch_io_create _dispatch_io_read \
        _dispatch_set_target_queue _dispatch_suspend _dispatch_resume \
        _dispatch_activate _os_workgroup_create _os_workgroup_join \
        _os_workgroup_interval_start
    check "$arch: public dispatch headers probe" headers_probe "$arch" "$out/$arch-graphyx"
done

echo "libdispatch: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
