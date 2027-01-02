#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the same-layer-acyclic pair, touches libbase's exported base.h and
# asks ninja what it would do next. Only the two sources that include base.h
# may recompile (forge's depfiles name the header; libbase/src/extra.c and
# libuser/plain.c include extra.h instead), followed by the two dylib links
# those objects feed and their copies into the sysroot (S01): base.h, which
# libuser reads from libbase's part, and the two relinked dylibs.
#
# Then ninja runs. The touch left base.h's bytes as they were, so its staged
# copy keeps its mtime and libuser compiles nothing.
#
# forge test sets FORGE to the forge that runs this script.
#
# Each run copies its tree to a new directory under forge-tests/ in BUILD_DIR
# (default: the generated build/) and deletes nothing (AGENTS.md), so runs
# accumulate there.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/forge-tests"
mkdir -p "$tests"
tree=$(mktemp -d "$tests/header-edit.XXXXXX")
cp -R "$root/Tests/forge/same-layer-acyclic/." "$tree"

# The fixture's own build directory, whatever BUILD_DIR the caller has.
BUILD_DIR="$tree/build" "$FORGE" --root "$tree" build -t x86_64-graphyx libuser
touch "$tree/libbase/include/base.h"
plan=$(ninja -C "$tree/build/x86_64-graphyx" -n -d explain 2>&1)

# Each line ninja would run ends in its output: "-o <output>" for a compile
# or link, "cp <input> <output>" for a copy into the sysroot.
rebuilt=$(while read -r line; do
    if [[ $line == '['*'] '* ]]; then
        printf '%s\n' "${line##* }"
    fi
done <<<"$plan" | sort)
expected=$(printf '%s\n' \
    libbase/libbase.dylib \
    libbase/src_base.c.o \
    libuser/libuser.dylib \
    libuser/user.c.o \
    sysroot/libbase/usr/include/base.h \
    sysroot/libbase/usr/lib/libbase.dylib \
    sysroot/libuser/usr/lib/libuser.dylib | sort)
if [ "$rebuilt" != "$expected" ]; then
    printf '%s\n' "$plan" >&2
    printf 'header-edit: ninja would build:\n%s\nexpected exactly:\n%s\n' \
        "${rebuilt:-nothing}" "$expected" >&2
    exit 1
fi

deps=$(ninja -C "$tree/build/x86_64-graphyx" -t deps libuser/user.c.o)
if ! grep -qx '    sysroot/libbase/usr/include/base.h' <<<"$deps"; then
    printf '%s\n' "$deps" >&2
    echo "header-edit: libuser/user.c.o did not read base.h from the sysroot" >&2
    exit 1
fi

ran=$(ninja -C "$tree/build/x86_64-graphyx" -v)
if grep -q -- '-o libuser/' <<<"$ran"; then
    printf '%s\n' "$ran" >&2
    echo "header-edit: an unchanged staged base.h rebuilt libuser" >&2
    exit 1
fi
echo "header-edit: base.h rebuilds its 2 includers and 2 links only"
