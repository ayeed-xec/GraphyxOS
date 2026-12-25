#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libfirehose_kernel (Manifests/libfirehose_kernel), for x86_64 and arm64, by
# the steps the kernel build takes: fetch the pinned Apple libdispatch,
# install the header, run xnu's exporthdrs pass (Kernel/make.sh), build the
# archive against the exported headers. Then the two things the kernel needs
# of it are checked: a kernel unit compiles against the installed header, and
# the unit, the archive and stand-ins for what the kernel supplies link with
# the stage-1 ld64 with nothing undefined.
#
# Needs what Kernel/make.sh needs: FORGE, and the stage-1 build tools and LLVM on
# PATH. Every check that can fail is counted; the last line is the count
# (test.toml's expect).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/toolchain/libfirehose-kernel
component=$root/Manifests/libfirehose_kernel
base=${BUILD_DIR:-$root/.scratch}/libfirehose-kernel
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

pass=0
fail=0
ok() {
    pass=$((pass + 1))
}
bad() {
    fail=$((fail + 1))
    echo "FAIL: $*" >&2
}
# check <description> <command...>: one counted check
check() {
    local what=$1
    shift
    if "$@"; then ok; else bad "$what"; fi
}
contains() {
    grep -q -F -e "$1" "$2"
}

[ -n "${FORGE:-}" ] || {
    echo "libfirehose-kernel: FORGE is not set (Kernel/make.sh needs it)" >&2
    exit 1
}
for tool in clang clang++ llvm-nm llvm-objdump unifdef; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "libfirehose-kernel: $tool is not on PATH" >&2
        exit 1
    }
done

if ! bash "$component/fetch.sh" >"$work/fetch.log" 2>&1; then
    cat "$work/fetch.log" >&2
    echo "libfirehose-kernel: Manifests/libfirehose_kernel/fetch.sh failed" >&2
    exit 1
fi
if ! bash "$root/Tools/toolchain/ld64.sh" >"$work/ld64.log" 2>&1; then
    cat "$work/ld64.log" >&2
    echo "libfirehose-kernel: Tools/toolchain/ld64.sh failed" >&2
    exit 1
fi
LD64=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin)/ld64
src=$root/build/vendor/apple-libdispatch

# The symbols the library takes from the kernel. xnu defines the first six
# (libkern/os/log.c and its neighbours); the rest are kernel routines.
wanted=(___firehose_allocate ___firehose_buffer_kernel_chunk_count ___firehose_buffer_push_to_logd
    ___firehose_critical_region_enter ___firehose_critical_region_leave ___firehose_num_kernel_io_pages
    _current_thread _mach_continuous_time _panic _thread_tid)

for arch in x86_64 arm64; do
    sdk=$work/sdk-$arch
    xnu=$work/xnu-$arch/$arch-graphyx/xnu

    # The header, before anything of xnu exists.
    # TMPDIR points at an empty directory of the run: the step must leave
    # nothing there (nor in /tmp), only the installed header.
    mkdir "$work/tmp-$arch"
    if TMPDIR=$work/tmp-$arch bash "$component/build.sh" header "$src" "$sdk" >"$work/header.$arch.log" 2>&1; then ok; else
        bad "$arch: build.sh header: $(cat "$work/header.$arch.log")"
    fi
    header=$sdk/usr/local/include/kernel/os/firehose_buffer_private.h
    check "$arch: the header is installed" test -f "$header"
    check "$arch: the header declares the kernel entry point" contains "__firehose_buffer_create" "$header"
    check "$arch: unifdef resolved KERNEL" test "$(grep -c -E '^#if(def|ndef)? .*\bKERNEL\b' "$header")" -eq 0
    stamp=$(stat -c %Y.%i "$header" 2>/dev/null)
    bash "$component/build.sh" header "$src" "$sdk" >"$work/header2.$arch.log" 2>&1
    check "$arch: a second install leaves the header alone" test "$(stat -c %Y.%i "$header" 2>/dev/null)" = "$stamp"
    check "$arch: and says so" contains "is up to date" "$work/header2.$arch.log"
    check "$arch: the header step left files in TMPDIR" test -z "$(ls -A "$work/tmp-$arch")"
    check "$arch: the header step left files beside the header" \
        test "$(ls -A "$(dirname "$header")")" = "firehose_buffer_private.h"

    # xnu's exported headers, by the kernel build itself.
    if bash "$root/Kernel/make.sh" "$arch" "$work/xnu-$arch" exporthdrs >"$work/make.$arch.log" 2>&1; then ok; else
        bad "$arch: Kernel/make.sh exporthdrs: $(tail -n 5 "$work/make.$arch.log")"
    fi
    check "$arch: xnu exported its firehose headers" test -f "$xnu/obj/EXPORT_HDRS/libkern/firehose/chunk_private.h"

    if bash "$component/build.sh" archive "$arch" "$src" "$xnu/src" "$xnu/obj" "$sdk" \
        >"$work/archive.$arch.log" 2>&1; then ok; else
        bad "$arch: build.sh archive: $(cat "$work/archive.$arch.log")"
    fi
    archive=$sdk/usr/local/lib/kernel/libfirehose_kernel.a
    check "$arch: the archive is installed" test -f "$archive"
    # llvm-lipo cannot name the architecture of a thin archive (it takes one
    # for a bitcode file and crashes), so the member's header is read.
    cpu="X86_64 ALL"
    [ "$arch" != arm64 ] || cpu="ARM64 ALL"
    read -r -a magic <<<"$(llvm-objdump --macho --private-header "$archive" 2>/dev/null | grep -F MH_MAGIC_64)"
    check "$arch: the archive holds a $cpu object (got: ${magic[*]:1:2})" test "${magic[*]:1:2}" = "$cpu"

    llvm-nm --defined-only -g -j "$archive" 2>/dev/null | grep '^_' >"$work/defined.$arch"
    for symbol in ___firehose_buffer_create ___firehose_buffer_tracepoint_reserve \
        ___firehose_buffer_tracepoint_flush ___firehose_merge_updates \
        ___firehose_kernel_configuration_valid; do
        check "$arch: defines $symbol" grep -q -x -e "$symbol" "$work/defined.$arch"
    done
    # bzero is spelled ___bzero on x86_64 and _bzero on arm64; the rest is
    # the same list on both.
    got=$(llvm-nm -u -j "$archive" 2>/dev/null | grep '^_' | grep -v -x -e '_\{1,3\}bzero' |
        LC_ALL=C sort | tr '\n' ' ')
    want=$(printf '%s\n' "${wanted[@]}" | LC_ALL=C sort | tr '\n' ' ')
    check "$arch: takes from the kernel exactly the known symbols (got: $got)" test "$got" = "$want"

    # A second build of the same sources installs nothing new.
    bash "$component/build.sh" archive "$arch" "$src" "$xnu/src" "$xnu/obj" "$sdk" \
        >"$work/archive2.$arch.log" 2>&1
    check "$arch: a rebuild gives the same archive" contains "is up to date" "$work/archive2.$arch.log"
    # The object directory holds the same files after the second build as
    # after the first: nothing piles up there from one kernel build to the next.
    listing=$(cd "$xnu/obj/libfirehose_kernel" && printf '%s ' *)
    check "$arch: the object directory gained files on a rebuild ($listing)" \
        test "$listing" = "defined.txt firehose_buffer.o libfirehose_kernel.a "

    # A kernel unit against the installed header, as xnu's units find it
    # (-I$(SDKROOT)/usr/local/include/kernel), with xnu's exported headers.
    case $arch in
        x86_64) flags=(--target=x86_64-graphyx-macosx -mmacos-version-min=26.0 -arch x86_64 -Dx86_64 -DX86_64 -D__X86_64__ -DLP64 -DPAGE_SIZE_FIXED -mkernel -msoft-float) ;;
        arm64) flags=(--target=arm64-graphyx-macosx -mmacos-version-min=26.0 -arch arm64 -DARM64_BOARD_CONFIG_VIRTBOARD -march=armv8.5a -mbranch-protection=bti -Darm64 -DARM64 -D__ARM64__ -DLP64 -DPAGE_SIZE_FIXED -DXNU_BUILT_WITH_BTI -DARM_LARGE_MEMORY=1 -mkernel) ;;
    esac
    includes=()
    for dir in libkern osfmk bsd iokit pexpert libsa security san; do
        includes+=(-I "$xnu/obj/EXPORT_HDRS/$dir")
    done
    if clang "${flags[@]}" -c -O2 -nostdlibinc -fno-builtin -DAPPLE -DKERNEL -DKERNEL_PRIVATE \
        -DXNU_KERNEL_PRIVATE -DPRIVATE -D__MACHO__=1 -DXNU_TARGET_OS_OSX -DXNU_PLATFORM_MacOSX \
        "${includes[@]}" -I "$xnu/src/EXTERNAL_HEADERS" -I "$sdk/usr/local/include/kernel" \
        "$here/consumer.c" -o "$work/consumer.$arch.o" >"$work/consumer.$arch.log" 2>&1; then ok; else
        bad "$arch: a kernel unit does not compile against the installed header: $(head -n 5 "$work/consumer.$arch.log")"
    fi
    clang "${flags[@]}" -c -O2 -ffreestanding -fno-builtin -Wno-incompatible-library-redeclaration \
        "$here/kernel_side.c" -o "$work/kernel_side.$arch.o" >"$work/kernel_side.$arch.log" 2>&1 ||
        bad "$arch: kernel_side.c does not compile: $(head -n 5 "$work/kernel_side.$arch.log")"

    # The link, as xnu names the library: -L<sdk>/usr/local/lib/kernel -lfirehose_kernel.
    if clang++ "${flags[@]}" -nostdlib "--ld-path=$LD64" -Wl,-Z -Wl,-static -Wl,-e,_start \
        -o "$work/image.$arch" "$work/consumer.$arch.o" "$work/kernel_side.$arch.o" \
        "-L$sdk/usr/local/lib/kernel" -lfirehose_kernel >"$work/link.$arch.log" 2>&1; then ok; else
        bad "$arch: link: $(head -n 8 "$work/link.$arch.log")"
    fi
    check "$arch: the link says nothing" test ! -s "$work/link.$arch.log"
    llvm-nm "$work/image.$arch" >"$work/image.$arch.names" 2>&1
    check "$arch: the library's code is in the image" contains " ___firehose_buffer_create" "$work/image.$arch.names"
    check "$arch: nothing is left undefined" test -z "$(llvm-nm -u "$work/image.$arch" 2>&1)"
    # Without the stand-ins the same link must fail on the kernel's hooks.
    if clang++ "${flags[@]}" -nostdlib "--ld-path=$LD64" -Wl,-Z -Wl,-static -Wl,-e,_consumer_start \
        -o "$work/image-alone.$arch" "$work/consumer.$arch.o" \
        "-L$sdk/usr/local/lib/kernel" -lfirehose_kernel >"$work/alone.$arch.log" 2>&1; then
        bad "$arch: the link succeeded without the kernel's side"
    else ok; fi
    check "$arch: the failure names ___firehose_allocate" contains "___firehose_allocate" "$work/alone.$arch.log"
done

# The hooks the library leaves to the kernel are defined by the xnu in the tree.
check "xnu defines __firehose_allocate" grep -q -E '^__firehose_allocate\(' "$root/Kernel/xnu/libkern/os/log.c"
check "xnu defines __firehose_critical_region_enter" grep -q -E '^__firehose_critical_region_enter\(' "$root/Kernel/xnu/libkern/os/log.c"
check "xnu defines __firehose_buffer_push_to_logd" grep -q -E '^__firehose_buffer_push_to_logd\(' "$root/Kernel/xnu/libkern/os/log.c"
check "xnu defines __firehose_buffer_kernel_chunk_count" grep -q -E '^SECURITY_READ_ONLY_LATE\(uint8_t\) __firehose_buffer_kernel_chunk_count' "$root/Kernel/xnu/bsd/kern/subr_log.c"

echo "libfirehose-kernel: work in $work"
echo "libfirehose-kernel: $pass checks passed, $fail failed"
[ "$fail" -eq 0 ]
