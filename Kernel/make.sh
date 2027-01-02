#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

set -euo pipefail

if [ "$#" -lt 2 ]; then
    echo "usage: FORGE=<forge> $0 <x86_64|arm64> <run-dir> [make arguments...]" >&2
    exit 2
fi
arch=$1
shift
mkdir -p "$1"
run=$(cd "$1" && pwd -P)
shift
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"

target=$arch-graphyx
# arm64 is the VIRTBOARD board (ADR-11): plain arm64, xnu's own machine config
# from the arm64-virtboard patch series, and a KDKROOT that holds our board
# support (Manifests/xnu/KernelSupport/VIRTBOARD) instead of Apple's Kernel Debug
# Kit. It builds DEVELOPMENT: a RELEASE arm64 kernel refuses the static T0
# (bsd/kern/mach_loader.c), so DEVELOPMENT is the configuration that boots.
case "$arch" in
    x86_64)
        configs=(ARCH_CONFIGS=X86_64 KERNEL_CONFIGS=RELEASE)
        build_name=RELEASE_X86_64
        ;;
    arm64)
        kdk=$run/$target/kdk
        kernel_configs=DEVELOPMENT
        configs=(ARCH_CONFIGS=ARM64 MACHINE_CONFIGS=VIRTBOARD ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG=arm64
            KDKROOT="$kdk" KERNEL_CONFIGS="$kernel_configs")
        build_name=DEVELOPMENT_ARM64_VIRTBOARD
        ;;
    *)
        echo "error: arch must be x86_64 or arm64, not $arch" >&2
        exit 2
        ;;
esac

bsdutils=$(dirname "$(command -v byacc)")/../libexec/bsdutils
PATH=$bsdutils:$PATH
for tool in config sed awk byacc unifdef mig csh; do
    command -v "$tool" >/dev/null || {
        echo "error: $tool is not on PATH" >&2
        exit 1
    }
done
for tool in sed awk; do
    [ "$(command -v "$tool")" = "$bsdutils/$tool" ] || {
        echo "error: $tool resolves to $(command -v "$tool"), not $bsdutils/$tool" >&2
        exit 1
    }
done

mkdir -p "$run/bin"
Tools/iig/build.sh --out "$run/bin/iig"
PATH=$run/bin:$PATH

jobs=${JOBS:-$(nproc)}

# The link tools (Docs/STATUS.md WP1.4a; the integration recipe of the link
# tools): Apple's ld64 with cctools' archiver and strip, the kernel's compiler
# builtins, Apple's libfirehose_kernel source, and our Mach-O setup programs.
# The first three are cache entries (a no-op when present); the setup programs
# are built per run until the build-tools entry carries them.
bash Tools/toolchain/ld64.sh -j "$jobs"
bash Tools/toolchain/compiler-rt-kext.sh -j "$jobs"
bash Manifests/libfirehose_kernel/fetch.sh
ld64_bin=$(bash Tools/toolchain/ld64.sh --print-bin)
cc_kext=$(bash Tools/toolchain/compiler-rt-kext.sh --print-archive)
xs=$run/$target/xnu-setup/bin
bash Tools/xnu-setup/build.sh "$xs"

# Our corecrypto (ADR-12, ADR-63): the archive is built by forge into this run and
# linked by path. The name -lcc_kext belongs to the compiler builtins above.
BUILD_DIR=$run "$FORGE" build -t "$target" libcc_kext >"$run/libcc_kext.log" 2>&1 || {
    echo "error: building libcc_kext failed; see $run/libcc_kext.log" >&2
    exit 1
}
corecrypto=$run/$target/libcc_kext/libcc_kext.a

# Every program the link runs is named by path and must come from a toolchain
# cache: the stage-1 LLVM that compiles the kernel, or build/toolchain. A bare
# name would fall through to the host's GNU binutils (ADR-17), and for a Darwin
# target clang's driver looks the linker up by name unless --ld-path names it.
llvm=$(cd "$(dirname "$(readlink -f "$(type -P clang)")")/.." && pwd -P)
nm_tool=$llvm/bin/llvm-nm
lipo_tool=$llvm/bin/llvm-lipo
dsym_tool=$llvm/bin/dsymutil
for tool in "$ld64_bin/ld64" "$ld64_bin/cctools-libtool" "$ld64_bin/cctools-strip" "$nm_tool" \
    "$lipo_tool" "$dsym_tool" "$cc_kext" "$corecrypto" "$xs/setsegname" "$xs/kextsymboltool" \
    "$xs/installfile" "$xs/newvers" "$xs/plutil"; do
    resolved=$(readlink -f "$tool" || true)
    case $resolved in
        "$root"/build/toolchain/* | "$llvm"/* | "$run"/*) ;;
        *)
            echo "error: link input $tool resolves to '$resolved', outside the toolchain caches and this run" >&2
            exit 1
            ;;
    esac
    [ -f "$resolved" ] || {
        echo "error: link input $tool is missing" >&2
        exit 1
    }
done
# Not through a pipe: grep -q stops reading at the match, and a program still
# printing its version then dies of SIGPIPE, which pipefail reports as a failure.
ld64_version=$("$ld64_bin/ld64" -v 2>&1) || true
grep -q 'PROJECT:ld64-' <<<"$ld64_version" || {
    echo "error: $ld64_bin/ld64 does not report itself as Apple ld64" >&2
    exit 1
}
linker=("clang++" "--target=$target-macosx" -nostdlib "--ld-path=$ld64_bin/ld64" "-Wl,-Z")
driven=$("${linker[@]}" -### -x c /dev/null -o "$run/link-probe" 2>&1 | tail -n 1)
driven=${driven#"${driven%%[![:space:]]*}"}
case $driven in
    \""$ld64_bin/ld64"\"*) ;;
    *)
        echo "error: clang++ would run this as the kernel linker, not $ld64_bin/ld64: $driven" >&2
        exit 1
        ;;
esac
for tool in "$ld64_bin"/* "$nm_tool" "$lipo_tool" "$dsym_tool"; do
    tool_version=$("$tool" --version </dev/null 2>&1) || true
    if grep -q 'GNU Binutils' <<<"$tool_version"; then
        echo "error: $tool is a GNU binary utility" >&2
        exit 1
    fi
done

BUILD_DIR=$run "$FORGE" build xnu -t "$target" --ninja-only
"$FORGE" sdk -t "$target" >/dev/null

src=$run/$target/xnu/src
# A test kernel (Tests/boot/smoke-xnu-commpage.sh): KERNEL_TEST_PATCH names a
# patch that goes onto this run's copy only, after the series. It is never a
# way to change the kernel that ships: that is a series entry.
if [ -n "${KERNEL_TEST_PATCH:-}" ]; then
    test_patch=$(readlink -f "$KERNEL_TEST_PATCH")
    (cd "$src" && patchseries -p1 "$test_patch")
fi
if [ "$arch" = arm64 ]; then
    # KernelSupport headers (start.s's tunables, pmap.c's SART) are on every
    # unit's include path through KDKROOT, so they are staged before any pass.
    bash Manifests/xnu/KernelSupport/VIRTBOARD/build.sh stage "$kdk"
fi
# xnu's config generator is a csh script with #!/bin/csh; hosts without
# /bin/csh (Linux build servers) run the copy in this build through the csh
# that the check above found on PATH. The pristine tree is not touched.
if [ ! -x /bin/csh ]; then
    csh_bin=$(type -P csh)
    doconf=$src/SETUP/config/doconf
    if [ "$(head -n 1 "$doconf")" = '#!/bin/csh -f' ]; then
        { printf '#!%s -f\n' "$csh_bin"; tail -n +2 "$doconf"; } >"$doconf.new"
        chmod 0755 "$doconf.new"
        mv "$doconf.new" "$doconf"
    fi
fi
obj=$run/$target/xnu/obj
setup=$obj/SETUP
mkdir -p "$obj/hostcompat"
printf '#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\n#include <fcntl.h>\n' >"$obj/hostcompat/libc.h"
printf '#define _GNU_SOURCE 1\n#include <errno.h>\n#define getprogname() program_invocation_short_name\n' >"$obj/hostcompat/host.h"

# The two libkern parsers ship upstream as Bison output, which VENDORS prunes
# (ADR-17), and xnu's Makefiles have no rule for them: Apple checks the output
# in. They are regenerated here with byacc, by the steps each grammar records
# in its own header comment: the grammar's first 50 lines (its licence), then
# the parser with the skeleton's <stdio.h> edited as the comment says. byacc's
# skeleton also includes <stdlib.h>, for realloc and free; the kernel has no
# such header on libkern's include path, and the grammars' kernel prologue is
# what supplies both (YYSTACK_REALLOC and the free macro), so that line goes
# the way of <stdio.h>.
# yacc_parser <grammar> <prefix> <stdio.h edit: from> <to> <output>...
yacc_parser() {
    local y=$src/libkern/c++/$1.y tab=$obj/parsers/$1.tab.c from=$3 to=$4 out line n=0 hook=0
    mkdir -p "$obj/parsers"
    for out in "${@:5}"; do
        if [ -e "$src/$out" ]; then
            echo "error: $out is in the patched tree; VENDORS prunes it and the build regenerates it" >&2
            exit 1
        fi
    done
    byacc -p "$2" -o "$tab" "$y"
    {
        while [ "$n" -lt 50 ] && IFS= read -r line; do
            printf '%s\n' "$line"
            n=$((n + 1))
        done <"$y"
        while IFS= read -r line; do
            case $line in
                '#include <stdlib.h>'*) continue ;;
                *'YYSTACK_REALLOC(data->s_base,'*) hook=1 ;;
            esac
            printf '%s\n' "${line/"$from"/"$to"}"
        done <"$tab"
        [ "$hook" -eq 1 ] || {
            echo "error: $(command -v byacc) writes parsers without YYSTACK_REALLOC (byacc series entry 02);" \
                "rebuild the build tools (forge bootstrap buildtools, or Tools/toolchain/buildtools/build.sh)" \
                "and put build/toolchain/buildtools-$(bash "$root/Tools/toolchain/buildtools/key.sh")/bin first on PATH" >&2
            exit 1
        }
    } >"$obj/parsers/$1.out"
    for out in "${@:5}"; do
        cp "$obj/parsers/$1.out" "$src/$out"
    done
}
yacc_parser OSUnserialize OSUnserialize stdio.h stddef.h libkern/c++/OSUnserialize.cpp
yacc_parser OSUnserializeXML OSUnserializeXML '#include <stdio.h>' '' \
    libkern/libkern/c++/OSUnserializeXMLSharedImplementation.h \
    iokit/System/OSUnserializeXMLSharedImplementation.h

stamp=$(($(date +%s) + 2))
seed() {
    local dir=$setup/$1 bin=$2
    shift 2
    mkdir -p "$dir"
    for f in "$@"; do
        touch -d "@$stamp" "$dir/$f"
    done
    cp "$bin" "$dir/$(basename "$dir")"
    touch -d "@$((stamp + 1))" "$dir/$(basename "$dir")"
}
seed config "$(command -v config)" parser.c parser.h lexer.yy.c lexer.yy.h \
    externs.o main.o mkheaders.o mkioconf.o mkmakefile.o openp.o searchp.o lexer.yy.o parser.o
for t in kextsymboltool setsegname installfile; do
    seed "$t" "$xs/$t" "$t.o"
done

# libdispatch's kernel buffer header, which xnu's units include, goes into a
# kernel SDK root of this run, ahead of the kernel's compile; the archive
# follows xnu's exporthdrs pass, which it compiles against.
ksdk=$run/$target/kernel-sdk
bash Manifests/libfirehose_kernel/build.sh header build/vendor/apple-libdispatch "$ksdk"

demoted=(missing-include-dirs poison-system-directories reserved-identifier pointer-to-int-cast
    void-pointer-to-int-cast void-pointer-to-enum-cast implicit-int-conversion unused-but-set-variable
    unsafe-buffer-usage vla gnu-folding-constant implicit-int-float-conversion)
extra=(-I"$root/Kernel/libcc_kext/include" -I"$ksdk/usr/local/include/kernel")
for w in "${demoted[@]}"; do
    extra+=("-Wno-error=$w")
done

# What the kernel says it is (ADR-840). `uname -r` and kern.osrelease give the
# Darwin release of macOS 26.5, as programs expect, and that is also the
# version of the kernel's com.apple.kpi.* symbol sets. The version of Apple's
# source we build is in the build root, where a Mac has it
# ("root:xnu-12377.81.4~5/RELEASE_ARM64_T6030" on macOS 26.3), and the builder
# in front of it says who built this kernel.
darwin_version=25.5.0
xnu_version=12377.121.6

# BUILD_LTO=0: ld64 is built without libLTO, and the units would be bitcode
# it leaves out of the link (the LTO decision of the link tools). For a kext or
# kernel link with LTO, clang's driver hands the linker
# -disable-atexit-based-global-dtor-lowering; without LTO the code generator
# runs at compile time, so C++ units get it there (OTHER_CXXFLAGS), or every
# static destructor would be registered through __cxa_atexit, which the kernel
# does not have.
vars=(SRCROOT="$src" OBJROOT="$obj" DSTROOT="$run/$target/xnu/dst"
    "${configs[@]}" PLATFORM=MacOSX
    RC_DARWIN_KERNEL_VERSION="$darwin_version"
    KERNEL_BUILDER=GRAPHYX KERNEL_BUILD_OBJROOT="xnu-$xnu_version~1/$build_name"
    MIGCC="$(type -P clang)" CC="clang --target=$target-macosx" CXX="clang++ --target=$target-macosx"
    OTHER_IIG_FLAGS="--target=$target-macosx"
    XCRUN="$FORGE sdk -t $target" HOST_SDKROOT_RESOLVED=/ HOST_OS_VERSION=26.0
    HOST_CC="clang -fuse-ld=lld -idirafter $obj/hostcompat -include $obj/hostcompat/host.h" HOST_CODESIGN=true
    SYSCTL_HW_PHYSICALCPU=8 SYSCTL_HW_LOGICALCPU=8 MEMORY_SIZE=17179869184
    INSTALL=install INSTALL_FLAGS="-m 0444" DATA_INSTALL_FLAGS="-m 0644"
    DATA_INSTALL_FLAGS_RO="-m 0444" EXEC_INSTALL_FLAGS="-m 0755"
    CFLAGS_EXTRA="${extra[*]}"
    BUILD_LTO=0 OTHER_CXXFLAGS="-mllvm -disable-atexit-based-global-dtor-lowering"
    LD="${linker[*]}"
    LIBTOOL="$ld64_bin/cctools-libtool" STRIP="$ld64_bin/cctools-strip"
    NM="$nm_tool" LIPO="$lipo_tool" DSYMUTIL="$dsym_tool"
    NEWVERS="$xs/newvers" PLUTIL="$xs/plutil"
    LD_KERNEL_LIBS="$corecrypto $cc_kext"
    LDFLAGS_KERNEL_SDK="-L$ksdk/usr/local/lib/kernel")

# Two passes: libfirehose_kernel.a is compiled against the headers the first
# pass exports, and the second pass links it. --output-sync=target keeps each
# unit's diagnostics together in the log, so the counts below read whole lines.
code=0
hdrs=0
(
    cd "$src"
    export AVAILABILITY_PL=$root/Tools/toolchain/availability.pl SDK_VERSION=26.0
    make -k -j"$jobs" --output-sync=target "${vars[@]}" exporthdrs || exit 3
    bash "$root/Manifests/libfirehose_kernel/build.sh" archive "$arch" "$root/build/vendor/apple-libdispatch" \
        "$src" "$obj" "$ksdk" || exit 4
    if [ "$arch" = arm64 ]; then
        # The board archive the kernel link force-loads (MakeInc.def), built
        # against the headers the first pass exported.
        for config in $kernel_configs; do
            bash "$root/Manifests/xnu/KernelSupport/VIRTBOARD/build.sh" lib "$kdk" "$config" "$src" "$obj" \
                "$ld64_bin/cctools-libtool" || exit 5
        done
    fi
    # The Kernel.framework kexts compile against (ADR-P7): DSTROOT already
    # carries exporthdrs' Headers; an installhdrs pass adds PrivateHeaders and
    # stops before the kernel link.
    make -k -j"$jobs" --output-sync=target "${vars[@]}" "$@"
) >"$run/$target/make.log" 2>&1 || code=$?
case $code in
    3 | 4 | 5) hdrs=$code ;;
esac

# xnu's own units: not the SETUP programs, not libfirehose_kernel's object. A
# failure is counted wherever make's message lands on a line, because parallel
# jobs interleave their output.
units=$(find "$obj" \( -path "$setup" -o -path "$obj/libfirehose_kernel" \) -prune -o \( -name '*.o' -o -name '*.cpo' \) -print | wc -l)
failed=$({ grep -aoE 'make\[[0-9]+\]: \*\*\* [^]]*\.(o|cpo)\] Error' "$run/$target/make.log" || true; } | wc -l)
for w in "${demoted[@]}"; do
    printf 'demoted -W%s raised %s times\n' "$w" "$(grep -c -- "\[-W$w\]" "$run/$target/make.log" || true)"
done

# Link facts, for people and for scripts: the kernel image, its header, its
# load commands and segment addresses, and what it leaves undefined.
facts=$run/$target/link-facts.txt
kernel=$(find "$obj" -maxdepth 2 -name 'kernel*.unstripped' ! -name '*.noctf' -print | head -n 1)
{
    printf 'arch %s\n' "$arch"
    printf 'headers-pass %s\n' "$([ "$hdrs" -eq 0 ] && echo ok || echo "failed ($hdrs)")"
    if [ -n "$kernel" ] && [ -f "$kernel" ]; then
        headers=$("$llvm/bin/llvm-objdump" --macho --private-headers "$kernel")
        printf 'kernel %s\n' "$kernel"
        printf 'size %s\n' "$(wc -c <"$kernel")"
        printf 'filetype %s\n' "$(grep -A1 'magic' <<<"$headers" | tail -n 1)"
        printf 'unixthread %s\n' "$(grep -c 'cmd LC_UNIXTHREAD' <<<"$headers")"
        printf 'uuid %s\n' "$(grep -m1 ' uuid ' <<<"$headers" | tr -s ' ' | cut -d' ' -f3)"
        grep -A3 'cmd LC_SEGMENT_64' <<<"$headers" | while read -r key value; do
            case $key in
                segname) seg=$value ;;
                vmaddr) printf 'segment %s %s\n' "$seg" "$value" ;;
            esac
        done
        "$nm_tool" -u "$kernel" >"$run/$target/undefined.txt"
        printf 'undefined %s\n' "$(wc -l <"$run/$target/undefined.txt")"
        image=${kernel%.unstripped}
        if [ ! -f "$image" ]; then image=$kernel; fi
        banner=$(LC_ALL=C grep -am1 -oE 'Darwin Kernel Version [0-9]+\.[0-9]+\.[0-9]+' "$image" || true)
        banner=${banner%%$'\n'*}
        printf 'version %s\n' "${banner:-none}"
    else
        printf 'kernel none\n'
    fi
} >"$facts"
echo "link facts: $facts"
echo "xnu make $arch: $units units compiled, $failed failed, make exit $code, log $run/$target/make.log"
