#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build Apple's ld64 and two cctools programs from a fetched cctools-port tree,
# without GNU make: the tree ships only autotools, so this script writes a
# build.ninja from the sources and runs ninja. The host compiler is clang with
# its own lld and llvm-ar (SYSTEM-DESIGN.md S02 stage-1/D8: no gcc, no
# binutils, no make). Tools/toolchain/ld64.sh calls it for the cache entry.
#
# usage: build.sh <src-dir> <install-dir> <obj-dir> [<jobs>]
#
# <src-dir> is a fetched cctools-port tree (Tools/toolchain/ld64/fetch.sh);
# <install-dir> receives usr/bin/{ld64,cctools-libtool,cctools-strip};
# <obj-dir> receives build.ninja and the objects. Both must be new or empty: nothing here deletes
# or overwrites files (AGENTS.md). DISPATCH_PREFIX names a prefix built by
# Tools/toolchain/libdispatch/build.sh (include/, lib/libdispatch.a and
# lib/libBlocksRuntime.a).
#
# What is installed, and why only this:
#   usr/bin/ld64     the linker (cctools/ld64). xnu's kernel link needs
#                    -kernel, -static, -r, -alias_list, -segaddr, -image_base,
#                    -seg_page_size and -segment_order, which ld64.lld does not
#                    implement (ADR-04).
#   usr/bin/cctools-libtool
#                    cctools' static archiver (cctools/misc/libtool.c with
#                    libstuff). xnu's arm64 static link calls it as
#                    "-ca -filelist <list> <objects> -o <archive>"
#                    (makedefs/MakeInc.kernel), which llvm-libtool-darwin
#                    refuses, and stage 1 does not build that tool at all.
#   usr/bin/cctools-strip
#                    cctools' strip (cctools/misc/strip.c). The kernel is
#                    linked with -add_split_seg_info, and llvm-strip 21 stops
#                    at any image that has LC_SEGMENT_SPLIT_INFO ("shared
#                    library is not yet supported"), whatever it is asked to
#                    remove.
# The two cctools programs carry a cctools- prefix because their own names are
# also those of GNU programs, which this build never runs (ADR-17): a prefixed
# name cannot be found by a lookup for the bare one, and xnu's makefiles take
# both tools as paths (LIBTOOL, STRIP). The archiver only looks at its name to
# see whether it was called as ranlib.
# cctools' nm and lipo are not built: llvm-nm takes the "-gj" the kernel build
# passes, and llvm-lipo the "-create" of a two-architecture install.
# Tests/toolchain/ld64-kernel-link holds each of these statements.
#
# The entry sits under usr/ and not directly under <install-dir>: forge takes the
# newest build/toolchain/*/bin for the build tools (Tools/forge/src/bootstrap.rs,
# buildtools_bin), and this entry must never be mistaken for them.
#
# No LTO: -DLTO_SUPPORT is not set, because stage 1 builds no libLTO (the
# component list in Tools/toolchain/llvm/build.sh is part of the LLVM cache
# key). ld64 then cannot read a bitcode object: it warns "ignoring file ...
# unknown-unsupported file format" and leaves the file out, so a link that
# needs one of its symbols fails as undefined. The kernel is therefore built
# with BUILD_LTO=0, which makes every object Mach-O.
#
# The include set and the HAVE_* defines below are what autoconf would have
# produced for this tree; they were established by compiling every source
# named here on this host, not copied from a configure run.

set -euo pipefail

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    echo "usage: $0 <src-dir> <install-dir> <obj-dir> [<jobs>]" >&2
    exit 2
fi

SRC=$(cd "$1" && pwd)
for dir in "$2" "$3"; do
    if [ -n "$(ls -A "$dir" 2>/dev/null)" ]; then
        echo "error: $dir is not empty; build into a new directory" >&2
        exit 1
    fi
done
mkdir -p "$2" "$3"
INSTALL_DIR=$(cd "$2" && pwd -P)
OBJ=$(cd "$3" && pwd -P)
JOBS=${4:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}

CCTOOLS=$SRC/cctools
LD64=$CCTOOLS/ld64
if [ ! -d "$LD64/src/ld" ] || [ ! -f "$CCTOOLS/misc/libtool.c" ] || [ ! -f "$CCTOOLS/misc/strip.c" ]; then
    echo "error: $SRC is not a cctools-port tree (no cctools/ld64/src/ld or cctools/misc/{libtool,strip}.c)" >&2
    exit 1
fi

# Five ld64 C++ sources and libcodedirectory.c include <dispatch/dispatch.h>,
# Snapshot.cpp includes <Block.h>, and every -fblocks object needs the blocks
# runtime. Neither library is in the CI image, so both come from the prefix
# Tools/toolchain/libdispatch/build.sh installs.
DISPATCH_PREFIX=${DISPATCH_PREFIX:-}
if [ -z "$DISPATCH_PREFIX" ]; then
    echo "error: DISPATCH_PREFIX is not set; build libdispatch first (Tools/toolchain/libdispatch/build.sh)" >&2
    exit 1
fi
DISPATCH_PREFIX=$(cd "$DISPATCH_PREFIX" && pwd -P)
for need in include/dispatch/dispatch.h include/Block.h lib/libdispatch.a lib/libBlocksRuntime.a; do
    if [ ! -f "$DISPATCH_PREFIX/$need" ]; then
        echo "error: $DISPATCH_PREFIX/$need is missing; it is not a libdispatch prefix" >&2
        exit 1
    fi
done

CXX=${CXX:-clang++}
CC=${CC:-clang}
for tool in "$CXX" "$CC" ld.lld ninja; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: $tool is required to build ld64" >&2
        exit 1
    }
done

# The two version numbers the tree's configure.ac carries: the cctools release
# (AC_INIT) and the ld64 release (-DLD64_VERSION_NUM). Without the second,
# ld64 reports "ld64-LD64_VERSION_NUM" and writes no linker version into
# LC_BUILD_VERSION.
CCTOOLS_VERSION=""
LD64_VERSION=""
while IFS= read -r line; do
    if [[ $line =~ ^AC_INIT\(\[cctools\],\ \[([0-9.]+)\] ]]; then
        CCTOOLS_VERSION=${BASH_REMATCH[1]}
    elif [[ $line =~ -DLD64_VERSION_NUM=([0-9.]+) ]]; then
        LD64_VERSION=${BASH_REMATCH[1]}
    fi
done <"$CCTOOLS/configure.ac"
if [ -z "$CCTOOLS_VERSION" ] || [ -z "$LD64_VERSION" ]; then
    echo "error: $CCTOOLS/configure.ac names no cctools or ld64 version" >&2
    exit 1
fi

# libstuff answers "which architecture is this host" from two configure
# constants (the Mach-O cpu type and subtype of the build host).
case $(uname -m) in
    x86_64) HOST_CPU=(-DEMULATED_HOST_CPU_TYPE=16777223 -DEMULATED_HOST_CPU_SUBTYPE=3) ;;
    aarch64 | arm64) HOST_CPU=(-DEMULATED_HOST_CPU_TYPE=16777228 -DEMULATED_HOST_CPU_SUBTYPE=0) ;;
    *)
        echo "error: no Mach-O cpu type is recorded here for a $(uname -m) host" >&2
        exit 1
        ;;
esac

# The prefix maps keep the source, object and libdispatch paths out of the
# binaries (assert() file names), and SOURCE_DATE_EPOCH pins __DATE__ and
# __TIME__, which Options.cpp prints for -v, to the pinned commit's date: a
# rebuild elsewhere (ld64.sh --verify) then produces the same bytes.
MAPS="-ffile-prefix-map=$SRC=/cctools-port -ffile-prefix-map=$OBJ=/obj -ffile-prefix-map=$DISPATCH_PREFIX=/libdispatch"
SOURCE_DATE_EPOCH=$(git -C "$SRC" log -1 --format=%ct 2>/dev/null || echo 0)
export SOURCE_DATE_EPOCH

# The define set is configure.h's minimum: the foreign shims in
# cctools/include/foreign only declare bcmp/bzero/bcopy/index/rindex when the
# HAVE_* macros say the C library lacks them, and glibc has them.
DEFINES=(-DHAVE_BCMP=1 -DHAVE_BZERO=1 -DHAVE_BCOPY=1 -DHAVE_INDEX=1 -DHAVE_RINDEX=1
    "-DLD64_VERSION_NUM=$LD64_VERSION")
INCLUDES=(-I"$LD64" -I"$LD64/src" -I"$LD64/src/ld" -I"$LD64/src/mach_o" -I"$LD64/src/3rd"
    -I"$LD64/src/3rd/include" -I"$LD64/src/abstraction" -I"$LD64/src/ld/parsers"
    -I"$CCTOOLS/include" -I"$CCTOOLS/include/foreign" -I"$DISPATCH_PREFIX/include")
# C++20: mach_o/ExportsTrie.h uses std::span and std::string_view::starts_with,
# which the tree's C++17 flags do not provide.
CXXFLAGS="-std=gnu++20 -fblocks -O2 -g0 -w $MAPS"
# The C support files in src/3rd and src/ld define reallocf, strlcpy, line_file
# and the code-directory helpers; libcodedirectory.c uses blocks and dispatch.
CFLAGS="-std=gnu11 -fblocks -O2 -g0 -w $MAPS"
# cctools' own flags (misc/Makefile.am AM_CFLAGS, libstuff/Makefile.am): no
# LTO_SUPPORT, so libstuff's bitcode readers are compiled out.
TOOL_DEFINES=(-DHAVE_BCMP=1 -DHAVE_BZERO=1 -DHAVE_BCOPY=1 -DHAVE_INDEX=1 -DHAVE_RINDEX=1
    -D__DARWIN_UNIX03 -D__LITTLE_ENDIAN__=1 "-DPROGRAM_PREFIX=\\\"\\\""
    "-DPACKAGE_NAME=\\\"cctools\\\"" "-DPACKAGE_VERSION=\\\"$CCTOOLS_VERSION\\\"" "${HOST_CPU[@]}")
TOOL_INCLUDES=(-I"$CCTOOLS/include" -I"$CCTOOLS/include/foreign" -I"$CCTOOLS/libstuff")

# LC_ALL=C: the object order on the link lines must not depend on the locale.
sources=$(cd "$LD64" && find src -name '*.cpp' -not -path 'src/other/*' | LC_ALL=C sort)
# src/other holds separate tools (objdump, unwinddump) with their own main.
csources=$(cd "$LD64" && find src -name '*.c' | LC_ALL=C sort)
# misc/Makefile.am links every cctools program with libmacho and libstuff.
# Their source lists are read from the tree's own Makefile.am files, so a
# file the tree keeps but does not build (libmacho's getsecbyname.c needs
# <crt_externs.h>) is not compiled here either.
am_sources() {
    # am_sources <dir>: the *.c words of <dir>/Makefile.am, one per line
    local dir=$1 line word
    while IFS= read -r line; do
        for word in $line; do
            case $word in
                *.c) [ -f "$CCTOOLS/$dir/$word" ] && printf '%s/%s\n' "$dir" "$word" ;;
            esac
        done
    done <"$CCTOOLS/$dir/Makefile.am"
    return 0
}
stuff=$({
    am_sources libmacho
    am_sources libstuff
} | LC_ALL=C sort -u)
if [ -z "$stuff" ]; then
    echo "error: $CCTOOLS/libstuff/Makefile.am names no sources" >&2
    exit 1
fi
objects=""
toolobjects=""
rules=""
for src in $sources; do
    obj=${src%.cpp}.o
    objects="$objects $obj"
    rules="$rules
build $obj: cxx $LD64/$src"
done
for src in $csources; do
    obj=${src%.c}.o
    objects="$objects $obj"
    rules="$rules
build $obj: csource $LD64/$src"
done
for src in $stuff; do
    obj=cctools/${src%.c}.o
    toolobjects="$toolobjects $obj"
    rules="$rules
build $obj: ctool $CCTOOLS/$src"
done
PROGRAMS=()
for name in libtool strip; do
    PROGRAMS+=("cctools-$name")
    rules="$rules
build cctools/misc/$name.o: ctool $CCTOOLS/misc/$name.c
build cctools-$name: link cctools/misc/$name.o$toolobjects
  libs ="
done

LIBS="$DISPATCH_PREFIX/lib/libdispatch.a $DISPATCH_PREFIX/lib/libBlocksRuntime.a -lpthread"
{
    printf '# Generated by Tools/toolchain/ld64/build.sh; do not edit.\n'
    printf 'cxxflags = %s\n\n' "$CXXFLAGS"
    printf 'cflags = %s\n\n' "$CFLAGS"
    printf 'includes = %s\n\n' "${INCLUDES[*]}"
    printf 'defines = %s\n\n' "${DEFINES[*]}"
    printf 'toolincludes = %s\n\n' "${TOOL_INCLUDES[*]}"
    printf 'tooldefines = %s\n\n' "${TOOL_DEFINES[*]}"
    # shellcheck disable=SC2016  # $cxxflags/$includes/$defines/$in/$out are ninja's, not the shell's
    printf 'rule cxx\n  command = %s $cxxflags $includes $defines -c $in -o $out -MD -MF $out.d\n  depfile = $out.d\n  deps = gcc\n\n' "$CXX"
    # shellcheck disable=SC2016  # $cflags/$includes/$defines/$in/$out are ninja's
    printf 'rule csource\n  command = %s $cflags $includes $defines -c $in -o $out -MD -MF $out.d\n  depfile = $out.d\n  deps = gcc\n\n' "$CC"
    # shellcheck disable=SC2016  # $cflags/$toolincludes/$tooldefines/$in/$out are ninja's
    printf 'rule ctool\n  command = %s $cflags $toolincludes $tooldefines -c $in -o $out -MD -MF $out.d\n  depfile = $out.d\n  deps = gcc\n\n' "$CC"
    # -fuse-ld=lld: without it the clang driver runs the host's "ld", which is
    # GNU ld where one is installed and nothing in the CI image.
    # shellcheck disable=SC2016  # $out/$in are ninja's, not the shell's
    printf 'rule link\n  command = %s -fuse-ld=lld -Wl,--build-id=none -o $out $in $libs\n\n' "$CXX"
    printf '%s\n' "$rules"
    printf '\nbuild ld64: link%s\n  libs = %s\n' "$objects" "$LIBS"
    printf '\ndefault ld64 %s\n' "${PROGRAMS[*]}"
} >"$OBJ/build.ninja"

if ! ninja -C "$OBJ" -j "$JOBS" >"$OBJ/build.log" 2>&1; then
    grep -A 12 '^FAILED:' "$OBJ/build.log" | cut -c 1-400 >&2 || true
    echo "error: the ld64 build failed; the whole log is $OBJ/build.log" >&2
    exit 1
fi
mkdir -p "$INSTALL_DIR/usr/bin"
install -m 0755 "$OBJ/ld64" "$INSTALL_DIR/usr/bin/ld64"
for program in "${PROGRAMS[@]}"; do
    install -m 0755 "$OBJ/$program" "$INSTALL_DIR/usr/bin/$program"
done

# ld64 prints its version on stderr. A linker that does not name the pinned
# release was built from something else.
version=$("$INSTALL_DIR/usr/bin/ld64" -v 2>&1) || true
case $version in
    *"PROJECT:ld64-$LD64_VERSION"*) ;;
    *)
        echo "error: the built ld64 does not report version $LD64_VERSION:" >&2
        printf '%s\n' "$version" >&2
        exit 1
        ;;
esac
printf '%s\n' "$version" >"$INSTALL_DIR/ld64.version"
echo "ld64: built ld64 $LD64_VERSION and cctools $CCTOOLS_VERSION ${PROGRAMS[*]} into $INSTALL_DIR/usr/bin"
