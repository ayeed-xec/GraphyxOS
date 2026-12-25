#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build libclang_rt.cc_kext.a, compiler-rt's builtins for kernel code, from
# the fetched tree (fetch.sh) with the clang on PATH: one static archive per
# slice, joined into a universal archive. No cmake runs; ninja schedules the
# compiles.
#
# usage: build.sh <src-dir> <install-dir> <obj-dir> [<jobs>]
#
# <install-dir> receives lib/darwin/libclang_rt.cc_kext.a, the place it has
# in a clang resource directory, and LICENSE.TXT. Both directories must be
# new or empty: nothing here deletes files (AGENTS.md).
#
# What is built. Upstream's cmake builds "cc_kext" from the builtins of each
# architecture with -mkernel and -DKERNEL_USE, plus the profile runtime's
# Darwin sources (InstrProfiling*, without the library-facing writer). This
# script takes the same sources by a rule instead of by reading cmake: every
# C file directly in lib/builtins, which are the portable implementations,
# except
#   - the 128-bit and x87 long double routines (*tf*, *tc3, *xf*, *xc3) and
#     the __bf16 ones (*bf*): no Darwin target has a 128-bit long double, and
#     kernel code has no x87;
#   - the files that need a hosted C library or are for other systems, named
#     in HOSTED below.
# The assembly variants under x86_64/ and aarch64/ are left out: they only
# make faster what the C files already do. A file the rule selects and the
# compiler rejects fails the build, so a new upstream file cannot go missing
# unnoticed.
#
# Each slice is compiled with the code-generation flags xnu gives its kernel
# code for that architecture (makedefs/MakeInc.def: -mkernel, and
# -msoft-float as well on x86_64, which to clang means no implicit
# floating-point code), so the builtins are kernel code like their callers.

set -euo pipefail

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    echo "usage: $0 <src-dir> <install-dir> <obj-dir> [<jobs>]" >&2
    exit 2
fi
for dir in "$2" "$3"; do
    if [ -n "$(ls -A "$dir" 2>/dev/null)" ]; then
        echo "error: $dir is not empty; build into a new directory" >&2
        exit 1
    fi
done
mkdir -p "$2" "$3"
ROOT="$(cd "$1" && pwd -P)/compiler-rt"
SRC="$ROOT/lib/builtins"
PROFILE="$ROOT/lib/profile"
INC="$ROOT/include"
OUT="$(cd "$2" && pwd -P)"
OBJ="$(cd "$3" && pwd -P)"
JOBS=${4:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}

for tool in clang ninja llvm-ar llvm-lipo; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: $tool is required to build the kernel builtins" >&2
        exit 1
    }
done
[ -f "$SRC/udivti3.c" ] || {
    echo "error: $SRC holds no builtins; fetch the tree first (fetch.sh)" >&2
    exit 1
}
PROFILE_SOURCES=(
    InstrProfiling
    InstrProfilingBuffer
    InstrProfilingPlatformDarwin
    InstrProfilingWriter
    InstrProfilingInternal
    InstrProfilingVersionVar
)
for name in "${PROFILE_SOURCES[@]}"; do
    [ -f "$PROFILE/$name.c" ] || {
        echo "error: $PROFILE/$name.c is missing; fetch the tree again (fetch.sh --refetch)" >&2
        exit 1
    }
done
[ -f "$INC/profile/InstrProfData.inc" ] || {
    echo "error: $INC/profile/InstrProfData.inc is missing; fetch the tree again" >&2
    exit 1
}
ARCHIVER=$(command -v llvm-ar)
LIPO=$(command -v llvm-lipo)

# Freestanding stand-ins for the hosted headers the upstream profile sources
# include for declarations only (they call none of these functions; the ones
# they do call, memcpy/memset, are builtins in the same archive).
SHIM=$OBJ/profile-shim
mkdir -p "$SHIM"
cat >"$SHIM/stdio.h" <<'EOF'
#ifndef PROFILE_STDIO_H
#define PROFILE_STDIO_H
typedef struct __profile_file FILE;
extern FILE *stderr;
int fprintf(FILE *, const char *, ...);
#endif
EOF
cat >"$SHIM/stdlib.h" <<'EOF'
#ifndef PROFILE_STDLIB_H
#define PROFILE_STDLIB_H
#include <stddef.h>
void *malloc(size_t);
void free(void *);
char *getenv(const char *);
#endif
EOF
cat >"$SHIM/string.h" <<'EOF'
#ifndef PROFILE_STRING_H
#define PROFILE_STRING_H
#include <stddef.h>
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
#endif
EOF
cat >"$SHIM/malloc.h" <<'EOF'
#ifndef PROFILE_MALLOC_H
#define PROFILE_MALLOC_H
#include <stddef.h>
#endif
EOF
cat >"$SHIM/inttypes.h" <<'EOF'
#ifndef PROFILE_INTTYPES_H
#define PROFILE_INTTYPES_H
#include <stdint.h>
#endif
EOF
cat >"$SHIM/unistd.h" <<'EOF'
#ifndef PROFILE_UNISTD_H
#define PROFILE_UNISTD_H
int getpagesize(void);
#endif
EOF

# Hosted or foreign: Apple's dynamic-linker versioning, the lock-based
# atomics (they take pthread or os locks), instruction-cache and
# executable-stack calls, ELF start files, emulated TLS, eprintf (stdio),
# the C++ personality, the dlopen-based OS version check and GCC nested
# function trampolines.
HOSTED=" apple_versioning atomic clear_cache crtbegin crtend emutls enable_execute_stack
 eprintf gcc_personality_v0 os_version_check trampoline_setup "

sources=()
for path in "$SRC"/*.c; do
    name=${path##*/}
    name=${name%.c}
    case $name in
        *tf* | *tc3 | *xf* | *xc3 | *bf*) continue ;;
    esac
    case $HOSTED in
        *[[:space:]]"$name"[[:space:]]*) continue ;;
    esac
    sources+=("$name")
done
[ "${#sources[@]}" -gt 100 ] || {
    echo "error: only ${#sources[@]} builtins selected from $SRC; the tree is not what this script expects" >&2
    exit 1
}

# slice name, then its flags.
SLICES=(
    "x86_64 --target=x86_64-graphyx-macosx -mkernel -msoft-float"
    "arm64 --target=arm64-graphyx-macosx -mkernel"
    "arm64e --target=arm64-graphyx-macosx -arch arm64e -mkernel"
)

# -g0 and the prefix map keep the checkout path out of the objects, and the
# archiver's D flag the time, so a rebuild elsewhere gives the same bytes.
{
    echo "cflags = -Os -g0 -std=c11 -ffreestanding -nostdlibinc -fno-builtin -fno-stack-protector -fvisibility=hidden -DVISIBILITY_HIDDEN -DKERNEL_USE -I$INC -isystem $SHIM -ffile-prefix-map=$ROOT=/compiler-rt -Wall -Wno-unused-command-line-argument"
    echo "rule compile"
    echo "  command = clang \$arch \$cflags -MD -MF \$out.d -c \$in -o \$out"
    echo "  depfile = \$out.d"
    echo "  description = CC \$out"
    echo "rule archive"
    echo "  command = $ARCHIVER rcsD --format=darwin \$out \$in"
    echo "  description = ARCHIVE \$out"
    echo "rule universal"
    echo "  command = $LIPO -create -output \$out \$in"
    echo "  description = UNIVERSAL \$out"
    slices=""
    for slice in "${SLICES[@]}"; do
        arch=${slice%% *}
        objects=""
        for name in "${sources[@]}"; do
            echo "build $OBJ/$arch/$name.o: compile $SRC/$name.c"
            echo "  arch = ${slice#* }"
            objects+=" $OBJ/$arch/$name.o"
        done
        for name in "${PROFILE_SOURCES[@]}"; do
            echo "build $OBJ/$arch/profile-$name.o: compile $PROFILE/$name.c"
            echo "  arch = ${slice#* }"
            objects+=" $OBJ/$arch/profile-$name.o"
        done
        echo "build $OBJ/$arch.a: archive$objects"
        slices+=" $OBJ/$arch.a"
    done
    echo "build $OUT/lib/darwin/libclang_rt.cc_kext.a: universal$slices"
    echo "default $OUT/lib/darwin/libclang_rt.cc_kext.a"
} >"$OBJ/build.ninja"

mkdir -p "$OUT/lib/darwin"
if ! ninja -C "$OBJ" -j "$JOBS" >"$OBJ/build.log" 2>&1; then
    grep -A 12 '^FAILED:' "$OBJ/build.log" >&2 || tail -n 40 "$OBJ/build.log" >&2
    echo "error: the kernel builtins failed to build; the whole log is $OBJ/build.log" >&2
    exit 1
fi
cp "$ROOT/LICENSE.TXT" "$OUT/LICENSE.TXT"

echo "compiler-rt-kext: ${#sources[@]} builtins and ${#PROFILE_SOURCES[@]} profile sources x ${#SLICES[@]} slices -> $OUT/lib/darwin/libclang_rt.cc_kext.a"
