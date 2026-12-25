#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Stages VIRTBOARD's kernel support directory where xnu's makefiles look for a
# Kernel Debug Kit (KDKROOT, makedefs/MakeInc.def) and builds the board
# archive the kernel link force-loads, lib<MACHINE>.os.<CONFIG>.a. Nothing in
# it comes from a KDK: README.md lists every file and the call site it is
# written from.
#
# usage: build.sh stage <kdkroot>
#        build.sh lib <kdkroot> <CONFIG> <xnu-src> <xnu-obj> <libtool>
#
# `stage` copies include/ into <kdkroot>/System/Library/KernelSupport, which
# xnu puts on every unit's include path. `lib` compiles src/*.c with the
# kernel's arm64 code-generation flags (plain arm64, -mkernel, BTI landing
# pads: Docs/DECISIONS.md, the VIRTBOARD ADRs) against the headers xnu's
# exporthdrs pass wrote, and archives them with cctools' libtool.

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
machine=VIRTBOARD

usage() {
    echo "usage: $0 stage <kdkroot> | lib <kdkroot> <CONFIG> <xnu-src> <xnu-obj> <libtool>" >&2
    exit 2
}

[ "$#" -ge 2 ] || usage
mode=$1
kdk=$2
support=$kdk/System/Library/KernelSupport

case $mode in
    stage)
        [ "$#" -eq 2 ] || usage
        mkdir -p "$support"
        cp -R "$here/include/." "$support/"
        echo "KernelSupport $machine: staged headers in $support"
        ;;
    lib)
        [ "$#" -eq 6 ] || usage
        config=$3
        src=$4
        obj=$5
        libtool=$6
        case $config in
            RELEASE | DEVELOPMENT) ;;
            *)
                echo "error: kernel config $config is not built for $machine" >&2
                exit 2
                ;;
        esac
        hdrs=$obj/EXPORT_HDRS
        [ -d "$hdrs/osfmk" ] || {
            echo "error: $hdrs has no exported headers; run xnu's exporthdrs pass first" >&2
            exit 1
        }
        out=$kdk/build/$config
        mkdir -p "$out" "$support"
        flags=(--target=arm64-graphyx-macosx -arch arm64 -march=armv8.5a -mbranch-protection=bti
            -mkernel -nostdlibinc -fno-builtin -fno-common -O2 -g
            -Werror -Wall -Wextra
            -DARM64_BOARD_CONFIG_VIRTBOARD -Darm64 -DARM64 -D__ARM64__ -DLP64 -DPAGE_SIZE_FIXED
            -DAPPLE -DKERNEL -DKERNEL_PRIVATE -DXNU_KERNEL_PRIVATE -DPRIVATE
            -DXNU_TARGET_OS_OSX -DXNU_PLATFORM_MacOSX "-D$config"
            -I"$here/include")
        flags+=(-I"$src/osfmk")
        for d in osfmk bsd libkern iokit pexpert libsa security san; do
            flags+=(-I"$hdrs/$d")
        done
        flags+=(-I"$src/EXTERNAL_HEADERS" -I"$src/osfmk/libsa")
        # src/machine.c restates two facts of osfmk/kern/ast.h, which this
        # unit's header view does not export; they must match the tree.
        for fact in '^__options_decl\(ast_t, uint32_t, \{$' \
            '^[[:space:]]+AST_URGENT[[:space:]]+= 0x04,$' \
            '^extern ast_t \*ast_pending\(void\);$'; do
            if ! grep -Eq -- "$fact" "$src/osfmk/kern/ast.h"; then
                echo "error: $src/osfmk/kern/ast.h no longer matches /$fact/, which src/machine.c restates" >&2
                exit 1
            fi
        done
        objs=()
        for c in "$here"/src/*.c "$here"/src/*.s; do
            base=$(basename "$c")
            o=$out/${base%.*}.o
            case $c in
                *.s) clang "${flags[@]}" -x assembler-with-cpp -c "$c" -o "$o" ;;
                *) clang "${flags[@]}" -c "$c" -o "$o" ;;
            esac
            objs+=("$o")
        done
        archive=$support/lib$machine.os.$config.a
        "$libtool" -static -o "$archive" "${objs[@]}"
        echo "KernelSupport $machine: built $archive"
        ;;
    *) usage ;;
esac
