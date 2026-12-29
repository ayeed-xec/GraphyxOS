#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Compare the C++ libraries' exports with LLVM's own lists for the Apple dylibs
# (ADR-196). libc++.1.dylib re-exports libc++abi.dylib, so a name of the ABI
# list may come from either; an export of libc++.1.dylib that the list does not
# name is an accident that a program could come to depend on. libc++abi exports
# exactly the names of its .exp lists, upstream's and the one of ours for the
# typed operator new and delete, which upstream compiles and does not list.
# No name may be in both: a second std::set_terminate would set a second handler.
#
# The x86_64 list of LLVM 21.1.6 is older than its source, as its README warns:
# abi/CHANGELOG.TXT adds the names of two changes that the list never got. An
# export that the changelog adds is taken as listed, and STALE holds the two
# names that the first of those changes replaced.
#
# Usage: Tools/ci/libcxx-exports.sh [--build-dir DIR] [--archs "a b"]
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
build_dir=${BUILD_DIR:-$root/build}
archs=(x86_64-graphyx arm64-graphyx)

while [ "$#" -gt 0 ]; do
    case $1 in
    --build-dir) build_dir=$2; shift 2 ;;
    --archs) read -r -a archs <<<"$2"; shift 2 ;;
    *)
        echo "usage: Tools/ci/libcxx-exports.sh [--build-dir DIR] [--archs \"a b\"]" >&2
        exit 2
        ;;
    esac
done

nm_bin=${LLVM_NM:-$(command -v llvm-nm || true)}
[ -n "$nm_bin" ] || {
    echo "error: llvm-nm not found; set LLVM_NM" >&2
    exit 1
}

STALE=$'__ZNSt3__127__from_chars_floating_pointEPKcS1_RdNS_12chars_formatE
__ZNSt3__127__from_chars_floating_pointEPKcS1_RfNS_12chars_formatE'

work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
failed=0
while IFS= read -r line; do
    # Without the platform's own underscore where all platforms are meant.
    if [[ $line =~ Symbol\ added:\ _?(_Z[A-Za-z0-9_]+) ]]; then
        printf '_%s\n' "${BASH_REMATCH[1]}"
    fi
done <"$root/Libraries/libcxx/lib/abi/CHANGELOG.TXT" | LC_ALL=C sort -u >"$work/added"
LC_ALL=C sort -u <<<"$STALE" >"$work/stale"

# report <what> <file>: a failure when the file has names in it.
report() {
    [ -s "$2" ] || return 0
    failed=1
    echo "error: $1:" >&2
    while IFS= read -r symbol; do
        printf '  %s\n' "$symbol"
    done <"$2" >&2
}

exports_of() {
    "$nm_bin" -gUj "$1" | LC_ALL=C sort -u
}

for arch in "${archs[@]}"; do
    cxx=$build_dir/$arch/libcxx/libc++.1.dylib
    abi=$build_dir/$arch/libcxxabi/libc++abi.dylib
    list=$root/Libraries/libcxx/lib/abi/${arch%%-*}-apple-darwin.libcxxabi.v1.stable.exceptions.nonew.abilist
    exports_of "$cxx" >"$work/cxx"
    exports_of "$abi" >"$work/abi"
    # A line of the list is {'is_defined': True, 'name': '_x', 'type': 'FUNC'}.
    while IFS= read -r line; do
        if [[ $line == *"'is_defined': True"* && $line =~ \'name\':\ \'([^\']+)\' ]]; then
            printf '%s\n' "${BASH_REMATCH[1]}"
        fi
    done <"$list" | LC_ALL=C sort -u >"$work/list"
    # personality-sjlj.exp is for 32-bit ARM.
    for exp in "$root"/Libraries/libcxxabi/lib/*.exp "$root"/Manifests/libcxxabi/*.exp; do
        case ${exp##*/} in
        personality-sjlj.exp) continue ;;
        esac
        while IFS= read -r line || [ -n "$line" ]; do
            line=${line%%#*}
            if [ -n "${line// /}" ]; then printf '%s\n' "${line// /}"; fi
        done <"$exp"
    done | LC_ALL=C sort -u >"$work/exp"

    LC_ALL=C sort -u "$work/cxx" "$work/abi" >"$work/both"
    LC_ALL=C comm -23 "$work/list" "$work/both" | LC_ALL=C comm -23 - "$work/stale" >"$work/lost"
    LC_ALL=C comm -23 "$work/cxx" "$work/list" | LC_ALL=C comm -23 - "$work/added" >"$work/extra"
    LC_ALL=C comm -23 "$work/exp" "$work/abi" >"$work/abi-lost"
    LC_ALL=C comm -13 "$work/exp" "$work/abi" >"$work/abi-extra"
    LC_ALL=C comm -12 "$work/cxx" "$work/abi" >"$work/twice"
    before=$failed
    report "$arch: in LLVM's ABI list, not exported" "$work/lost"
    report "$arch: libc++ exports it, LLVM's ABI list does not name it" "$work/extra"
    report "$arch: libc++ defines it again, it is libc++abi's" "$work/twice"
    report "$arch: in libc++abi's lists, not exported" "$work/abi-lost"
    report "$arch: libc++abi exports it, no list names it" "$work/abi-extra"
    if [ "$failed" = "$before" ]; then
        echo "libcxx $arch: $(wc -l <"$work/cxx") + $(wc -l <"$work/abi") exports cover the $(wc -l <"$work/list") names of the ABI list, no other"
    fi
done
exit "$failed"
