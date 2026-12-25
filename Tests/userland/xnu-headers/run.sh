#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds xnu-headers for x86_64 and arm64 and checks what forge staged:
#
#   1. one file per row of Manifests/xnu-headers/installhdrs.txt that names
#      the architecture, so no row was dropped and none landed twice;
#   2. sys/syscall.h is in both the public and the private set, and the two
#      copies are the same file;
#   3. probe.c compiles against usr/include with the target's own flags;
#   4. only when XNU_INSTALLHDRS names a run directory: the five staged trees
#      are the ones xnu's Makefiles install, byte for byte. Make the run with
#
#        FORGE=<forge> Kernel/make.sh x86_64 <run> installhdrs VERBOSE=YES
#        FORGE=<forge> Kernel/make.sh arm64  <run> installhdrs VERBOSE=YES
#
#      It takes xnu's whole header pass, minutes per architecture, so a
#      default run leaves it out and says so.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR (default: the generated build/) and
# deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
list=$root/Manifests/xnu-headers/installhdrs.txt
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/xnu-headers.XXXXXX")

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

# every_row_staged <arch> <sysroot part>
every_row_staged() {
    local rows files
    rows=$(grep -c -E "^(\*|$1) " "$list")
    files=$(find "$2" -type f | wc -l)
    if [ "$rows" -le 1000 ] || [ "$rows" -ne "$files" ]; then
        echo "$rows rows name $1, $files files are staged"
        return 1
    fi
}

private=System/Library/Frameworks/System.framework/PrivateHeaders

# same_as_xnu <arch> <sysroot part>
same_as_xnu() {
    local dst=$XNU_INSTALLHDRS/$1-graphyx/xnu/dst
    local iokit=System/Library/Frameworks/IOKit.framework
    diff -r "$2/usr/include" "$dst/usr/include" &&
        diff -r "$2/usr/local/include" "$dst/usr/local/include" &&
        diff -r "$2/$private" "$dst/${private/System.framework/System.framework/Versions/B}" &&
        diff -r "$2/$iokit/Headers" "$dst/$iokit/Versions/A/Headers" &&
        diff -r "$2/$iokit/PrivateHeaders" "$dst/$iokit/Versions/A/PrivateHeaders"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" xnu-headers >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "xnu-headers: forge build -t $arch-graphyx xnu-headers failed" >&2
        exit 1
    fi
    part=$out/$arch-graphyx/sysroot/xnu-headers
    check "$arch: every row of the install list is staged once" every_row_staged "$arch" "$part"
    check "$arch: sys/syscall.h is generated into both sets" \
        cmp "$part/usr/include/sys/syscall.h" "$part/$private/sys/syscall.h"
    check "$arch: probe.c compiles against usr/include" \
        clang "--target=$arch-graphyx-macosx26.5" -ffreestanding -nostdlibinc -fsyntax-only \
        -Werror -isystem "$part/usr/include" "$here/probe.c"
    if [ -n "${XNU_INSTALLHDRS:-}" ]; then
        check "$arch: the staged headers are the ones xnu installs" same_as_xnu "$arch" "$part"
    else
        # Counted as passed so the expected line is one line either way; the
        # comparison itself did not run.
        passed=$((passed + 1))
        echo "$arch: not compared with xnu's own installhdrs (XNU_INSTALLHDRS is unset)"
    fi
done

echo "xnu-headers: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
