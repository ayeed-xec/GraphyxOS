#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Print the content hash of every stage-1 tool and library in an install
# directory, as "sha256  bin/name" lines in the fixed order of the list, then
# one line for clang's resource headers. Every reader of tools.sha256 calls
# this — the build that records it, the `stage1.sh --verify` rebuild compared
# against it, and the checks of an installed entry, which compare this output
# with it — so all of them cover the same files in the same form.
#
# usage: hash-tools.sh <install-dir>   hashes the files below <install-dir>
#        hash-tools.sh --list          prints their paths, one per line

set -euo pipefail

# The stage-1 tool set: what stage 2 and the forge build need, and nothing else
# (SYSTEM-DESIGN.md S02 stage-1/D8). A glob over bin/ would also hash clang-21,
# clang-cl, clang-cpp and llvm-objcopy and would print "./clang" where the
# recorded list says "bin/clang", so a rebuild could never match.
# lib/libclang.so is a symlink; sha256sum hashes the library it names, whatever
# its version.
TOOLS=(bin/clang bin/clang++ bin/lld bin/ld.lld bin/ld64.lld bin/lld-link bin/wasm-ld bin/llvm-ar
    bin/llvm-nm bin/llvm-symbolizer bin/llvm-strip bin/llvm-objdump bin/llvm-lipo bin/llvm-readtapi
    bin/llvm-cov bin/dsymutil lib/libclang.so)

# clang compiles every C file against its resource headers (stddef.h,
# stdint.h, the intrinsics), so they are as much the toolchain as the binaries.
# The directory is named after the LLVM major version, which the pinned tag
# gives (llvmorg-21.1.6). Its line hashes the "sha256  path" list of every file
# below it, in byte order, so an added, missing, renamed or changed header
# changes the line.
tag=""
while IFS= read -r line; do
    case $line in
        "* Tag: llvmorg-"*) tag=${line#"* Tag: llvmorg-"} ;;
    esac
done <"$(dirname "${BASH_SOURCE[0]}")/_PROVENANCE"
if [ -z "$tag" ]; then
    echo "error: _PROVENANCE has no llvmorg-<version> tag" >&2
    exit 1
fi
HEADERS=lib/clang/${tag%%.*}/include
# compiler-rt's runtimes, which clang links for -fsanitize and --coverage. The
# directory is the host triple build.sh gives LLVM.
for runtime in asan asan_cxx asan_static profile ubsan_standalone; do
    TOOLS+=("lib/clang/${tag%%.*}/lib/$(uname -m)-unknown-linux-gnu/libclang_rt.$runtime.a")
done

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <install-dir>|--list" >&2
    exit 2
fi

if [ "$1" = "--list" ]; then
    printf '%s\n' "${TOOLS[@]}" "$HEADERS/"
    exit 0
fi

DIR=$1
if [ ! -d "$DIR" ]; then
    echo "error: $DIR is not a directory" >&2
    exit 1
fi

for tool in "${TOOLS[@]}"; do
    if [ ! -f "$DIR/$tool" ]; then
        echo "error: $DIR/$tool is missing" >&2
        exit 1
    fi
done

cd "$DIR"
sha256sum "${TOOLS[@]}"

headers=()
# The glob sorts by the collation order; bytes make it the same on every host.
export LC_ALL=C
shopt -s globstar nullglob dotglob
for f in "$HEADERS"/**; do
    [ -f "$f" ] && headers+=("$f")
done
if [ "${#headers[@]}" -eq 0 ]; then
    echo "error: $DIR/$HEADERS holds no headers" >&2
    exit 1
fi
digest=$(sha256sum -- "${headers[@]}" | sha256sum)
printf '%s  %s/\n' "${digest%% *}" "$HEADERS"
