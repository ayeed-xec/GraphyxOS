#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build libfirehose_kernel from the fetched Apple libdispatch (fetch.sh), the
# way the "libfirehose_kernel" target of libdispatch.xcodeproj does
# (PROVENANCE), into the places xnu's build looks for it under SDKROOT
# (makedefs/MakeInc.def: -I$(SDKROOT)/usr/local/include/kernel and
# -L$(SDKROOT)/usr/local/lib/kernel -lfirehose_kernel).
#
# usage: build.sh header <libdispatch-dir> <sdkroot>
#        build.sh archive <x86_64|arm64> <libdispatch-dir> <xnu-src> <xnu-obj>
#                 <sdkroot> [-- <compiler flags>]
#
# header   installs usr/local/include/kernel/os/firehose_buffer_private.h,
#          passed through unifdef with Apple's flags. xnu's own units include
#          it, so this step comes before the kernel is compiled; it needs
#          nothing from xnu.
# archive  compiles src/firehose/firehose_buffer.c and installs
#          usr/local/lib/kernel/libfirehose_kernel.a. The file includes
#          kernel headers, so this step comes after xnu's exporthdrs pass has
#          filled <xnu-obj>/EXPORT_HDRS, and before the kernel is linked.
#          Objects go to <xnu-obj>/libfirehose_kernel.
#
# Apple compiles the file outside xnu, against the Kernel.framework of an
# installed SDK. Here it is compiled as a unit of the kernel it is linked
# into, against the headers that very build exported, with the flags xnu
# gives its own units for the architecture (XNU_KERNEL_PRIVATE included: the
# other view of kern/debug.h wants the SDK's TargetConditionals.h). The
# architecture argument is Kernel/make.sh's and selects those flags: x86_64
# is RELEASE X86_64, arm64 is ARM64 VIRTBOARD (plain arm64 with BTI
# landing pads, ADR-11). Flags after
# "--" are added last, for a caller that builds another configuration.
#
# An installed file is replaced only when its content changes, by renaming a
# finished copy over it: an unchanged header keeps its time, so make does not
# rebuild the kernel units that include it.

set -euo pipefail

usage() {
    echo "usage: $0 header <libdispatch-dir> <sdkroot>" >&2
    echo "       $0 archive <x86_64|arm64> <libdispatch-dir> <xnu-src> <xnu-obj> <sdkroot> [-- <compiler flags>]" >&2
    exit 2
}

# install_file <new> <destination>: put <new> at <destination> unless the
# same bytes are already there.
install_file() {
    local new=$1 dest=$2
    if [ -f "$dest" ] && cmp -s "$new" "$dest"; then
        echo "libfirehose_kernel: $dest is up to date"
        return 0
    fi
    mkdir -p "$(dirname "$dest")"
    cp "$new" "$dest.new.$$"
    chmod 0644 "$dest.new.$$"
    mv -f "$dest.new.$$" "$dest"
    echo "libfirehose_kernel: installed $dest"
}

# install_text <text> <destination>: install_file for content held in the
# shell; the copy is made beside the destination and renamed over it.
install_text() {
    local text=$1 dest=$2
    if [ -f "$dest" ] && printf '%s' "$text" | cmp -s - "$dest"; then
        echo "libfirehose_kernel: $dest is up to date"
        return 0
    fi
    mkdir -p "$(dirname "$dest")"
    [ ! -e "$dest.new.$$" ] || {
        echo "error: $dest.new.$$ is in the way" >&2
        exit 1
    }
    printf '%s' "$text" >"$dest.new.$$"
    chmod 0644 "$dest.new.$$"
    mv -f "$dest.new.$$" "$dest"
    echo "libfirehose_kernel: installed $dest"
}

need() {
    local tool
    for tool in "$@"; do
        command -v "$tool" >/dev/null 2>&1 || {
            echo "error: $tool is required to build libfirehose_kernel" >&2
            exit 1
        }
    done
}

[ "$#" -ge 1 ] || usage
command=$1
shift

case $command in
    header)
        [ "$#" -eq 2 ] || usage
        src=$(cd "$1" && pwd -P)
        mkdir -p "$2"
        sdk=$(cd "$2" && pwd -P)
        need unifdef
        [ -f "$src/os/firehose_buffer_private.h" ] || {
            echo "error: $src holds no os/firehose_buffer_private.h; fetch the tree first (fetch.sh)" >&2
            exit 1
        }
        # unifdef writes to stdout and exits 0 when it changed nothing, 1 when
        # it did, 2 on an error. Its output is held in the shell, not in a
        # scratch file: nothing is left behind outside <sdkroot> (the "x"
        # keeps trailing newlines through the command substitution).
        text=$(
            status=0
            unifdef -DKERNEL=1 -DOS_FIREHOSE_SPI=1 -DOS_VOUCHER_ACTIVITY_SPI_TYPES=1 \
                -UOS_VOUCHER_ACTIVITY_SPI "$src/os/firehose_buffer_private.h" || status=$?
            printf 'x%s' "$status"
        )
        status=${text##*x}
        text=${text%x*}
        if [ "$status" -gt 1 ]; then
            echo "error: unifdef failed on os/firehose_buffer_private.h (exit $status)" >&2
            exit 1
        fi
        install_text "$text" "$sdk/usr/local/include/kernel/os/firehose_buffer_private.h"
        ;;
    archive)
        [ "$#" -ge 5 ] || usage
        arch=$1
        src=$(cd "$2" && pwd -P)
        xnu=$(cd "$3" && pwd -P)
        obj=$(cd "$4" && pwd -P)
        mkdir -p "$5"
        sdk=$(cd "$5" && pwd -P)
        shift 5
        more=()
        if [ "$#" -gt 0 ]; then
            [ "$1" = "--" ] || usage
            shift
            more=("$@")
        fi
        need clang llvm-ar llvm-nm
        [ -f "$src/src/firehose/firehose_buffer.c" ] || {
            echo "error: $src holds no src/firehose/firehose_buffer.c; fetch the tree first (fetch.sh)" >&2
            exit 1
        }
        exported=$obj/EXPORT_HDRS
        for header in libkern/firehose/chunk_private.h libkern/os/atomic_private.h osfmk/kern/debug.h; do
            [ -f "$exported/$header" ] || {
                echo "error: $exported/$header is missing; run xnu's exporthdrs pass first" >&2
                exit 1
            }
        done

        # The architecture flags of makedefs/MakeInc.def for the two
        # configurations Kernel/make.sh builds.
        case $arch in
            x86_64)
                flags=(--target=x86_64-graphyx-macosx -arch x86_64 -Dx86_64 -DX86_64 -D__X86_64__
                    -DLP64 -DPAGE_SIZE_FIXED -mkernel -msoft-float)
                ;;
            arm64)
                flags=(--target=arm64-graphyx-macosx -arch arm64 -DARM64_BOARD_CONFIG_VIRTBOARD
                    -march=armv8.5a -mbranch-protection=bti -Darm64 -DARM64 -D__ARM64__ -DLP64 -DPAGE_SIZE_FIXED
                    -DXNU_BUILT_WITH_BTI -DARM_LARGE_MEMORY=1 -UARM_LARGE_MEMORY_KERNONLY
                    -momit-leaf-frame-pointer -fno-strict-aliasing -D__API__=v4 -mkernel)
                ;;
            *)
                echo "error: arch must be x86_64 or arm64, not $arch" >&2
                exit 2
                ;;
        esac
        includes=(-I "$src" -I "$exported/libkern/firehose")
        for component in libkern osfmk bsd iokit pexpert libsa security san; do
            includes+=(-I "$exported/$component")
        done
        includes+=(-I "$xnu/EXTERNAL_HEADERS")

        out=$obj/libfirehose_kernel
        mkdir -p "$out"
        # -g0 and no build path in the object: the archive is the same bytes
        # wherever the kernel is built.
        clang "${flags[@]}" -c -O2 -g0 -nostdlibinc -fno-builtin -fno-common \
            -ftrivial-auto-var-init=zero -fsigned-bitfields -fmerge-all-constants \
            -mmacos-version-min=26.0 -DXNU_TARGET_OS_OSX -DXNU_PLATFORM_MacOSX \
            -DAPPLE -DKERNEL=1 -DKERNEL_PRIVATE -DXNU_KERNEL_PRIVATE -DPRIVATE -D__MACHO__=1 \
            -DDISPATCH_USE_DTRACE=0 -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 \
            -DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0 -Wno-packed \
            "${includes[@]}" ${more[@]+"${more[@]}"} \
            "$src/src/firehose/firehose_buffer.c" -o "$out/firehose_buffer.o"

        # The entry points xnu calls (libkern/os/log.c, bsd/kern/subr_log.c).
        llvm-nm --defined-only -g -j "$out/firehose_buffer.o" >"$out/defined.txt"
        for symbol in ___firehose_buffer_create ___firehose_buffer_tracepoint_reserve \
            ___firehose_buffer_tracepoint_flush ___firehose_merge_updates \
            ___firehose_kernel_configuration_valid; do
            grep -q -x -e "$symbol" "$out/defined.txt" || {
                echo "error: firehose_buffer.o does not define $symbol" >&2
                exit 1
            }
        done

        # One archive in the object directory, rebuilt in place like the
        # object (r replaces the one member), so repeated builds do not pile
        # up files there; installed only when its bytes change.
        llvm-ar rcsD --format=darwin "$out/libfirehose_kernel.a" "$out/firehose_buffer.o"
        install_file "$out/libfirehose_kernel.a" "$sdk/usr/local/lib/kernel/libfirehose_kernel.a"
        ;;
    *)
        usage
        ;;
esac
