#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds dyld, libdyld, libc++ and libc++abi for x86_64 and arm64 from the
# pinned Libraries/dyld (dyld-1378), Libraries/libcxx and Libraries/libcxxabi
# trees, together with libdyld's upward link dependencies, whose built outputs
# forge check-links reads, and, for each target, checks that:
#
#   1. forge build exits 0, forge's Mach-O check reports dyld/dyld (MH_DYLINKER)
#      and libdyld/libdyld.dylib (MH_DYLIB), and both are staged as
#      /usr/lib/dyld and /usr/lib/system/libdyld.dylib;
#   2. dyld is an MH_DYLINKER for the target with LC_ID_DYLINKER
#      /usr/lib/dyld;
#   3. dyld exports exactly __dyld_start, _dyld_all_image_infos and
#      _lldb_image_notifier;
#   4. libdyld.dylib is an MH_DYLIB for the target named
#      /usr/lib/system/libdyld.dylib;
#   5. libdyld has no plain LC_LOAD_DYLIB and links its lower half with
#      LC_LOAD_UPWARD_DYLIB (ADR-133);
#   6. libdyld exports the dyld API entry points (image lookup, dlopen,
#      dladdr, thread-local exit, shared-cache query);
#   7. forge check-links passes for libdyld (ADR-133, ADR-134);
#   8. libc++.a and libc++abi.a are non-empty static archives.
#
# That is eight checks per target, sixteen in all.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR (default: the generated build/) and
# deletes nothing (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "dyld: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/dyld.XXXXXX")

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

header_line() {
    llvm-objdump --macho --private-headers "$1" |
        grep -A2 '^Mach header' | tail -n 1
}

# built <build log> <cpu> <build-dir>
built() {
    grep -q "mach-o ok: dyld/dyld (MH_DYLINKER, $2)" "$1" &&
        grep -q "mach-o ok: libdyld/libdyld.dylib (MH_DYLIB, $2)" "$1" &&
        [ -s "$3/sysroot/dyld/usr/lib/dyld" ] &&
        [ -s "$3/sysroot/libdyld/usr/lib/system/libdyld.dylib" ]
}

# dyld_identity <cpu> <dyld>
dyld_identity() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$2")
    header_line "$2" | grep -q "MH_MAGIC_64" &&
        header_line "$2" | grep -qw "$1" &&
        header_line "$2" | grep -qw DYLINKER &&
        grep -A5 'cmd LC_ID_DYLINKER' <<<"$headers" | grep -q 'name /usr/lib/dyld '
}

# libdyld_identity <cpu> <dylib>
libdyld_identity() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$2")
    header_line "$2" | grep -q "MH_MAGIC_64" &&
        header_line "$2" | grep -qw "$1" &&
        header_line "$2" | grep -qw DYLIB &&
        grep -A5 'cmd LC_ID_DYLIB' <<<"$headers" | grep -q 'name /usr/lib/system/libdyld.dylib '
}

# links_upward <dylib>: no plain LC_LOAD_DYLIB; libsystem_c linked upward.
links_upward() {
    local headers
    headers=$(llvm-objdump --macho --private-headers "$1")
    ! grep -q 'cmd LC_LOAD_DYLIB' <<<"$headers" &&
        grep -A5 'cmd LC_LOAD_UPWARD_DYLIB' <<<"$headers" |
        grep -q 'name /usr/lib/system/libsystem_c.dylib '
}

# exports <file> <symbol>...
exports() {
    local file=$1 defined symbol
    shift
    defined=$(llvm-nm -gUj "$file")
    for symbol in "$@"; do
        if ! grep -qxF -- "$symbol" <<<"$defined"; then
            echo "missing export: $symbol"
            return 1
        fi
    done
}

# exact_exports <file> <symbol>...
exact_exports() {
    local file=$1
    shift
    diff -u <(printf '%s\n' "$@" | sort) <(llvm-nm -gUj "$file" | sort)
}

# link_subset <arch> <component>
link_subset() {
    BUILD_DIR=$out "$FORGE" --root "$root" check-links -t "$1-graphyx" "$2"
}

# static_archives <build-dir>
static_archives() {
    local a="$1/libcxx_static/libc++.a" b="$1/libcxxabi_static/libc++abi.a"
    [ -s "$a" ] && [ -s "$b" ] &&
        [ "$(llvm-ar t "$a" | wc -l)" -gt 0 ] &&
        [ "$(llvm-ar t "$b" | wc -l)" -gt 0 ]
}

for arch in x86_64 arm64; do
    case $arch in
        x86_64) cpu=X86_64 ;;
        arm64) cpu=ARM64 ;;
    esac
    build=$out/$arch-graphyx
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" \
        dyld libdyld libcxx_static libcxxabi_static \
        Libc libclosure libdispatch libmalloc libplatform libpthread \
        libsyscall >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "dyld: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 8))
        continue
    fi
    dyld=$build/dyld/dyld
    libdyld=$build/libdyld/libdyld.dylib
    check "$arch: build and Mach-O check" built "$out/$arch.log" "$cpu" "$build"
    check "$arch: dyld identity" dyld_identity "$cpu" "$dyld"
    check "$arch: dyld exports" exact_exports "$dyld" \
        __dyld_start _dyld_all_image_infos _lldb_image_notifier
    check "$arch: libdyld identity" libdyld_identity "$cpu" "$libdyld"
    check "$arch: libdyld links upward" links_upward "$libdyld"
    check "$arch: libdyld exports" exports "$libdyld" \
        __dyld_image_count __dyld_get_image_header _dlopen _dladdr \
        __tlv_atexit __dyld_shared_cache_contains_path
    check "$arch: libdyld link subset" link_subset "$arch" libdyld
    check "$arch: static archives" static_archives "$build"
done

echo "dyld: $passed passed, $failed failed"
