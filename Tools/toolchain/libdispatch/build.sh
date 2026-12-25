#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build swift-corelibs-libdispatch for the host, without GNU make or cmake:
# those are denied host tools (ADR-17, Tools/ci/check-host-tools.sh), so the
# compile set and the configuration header are written here and clang is called
# directly. The result is the static library ld64 links against (WP1.4a), which
# Ubuntu's archive does not provide.
#
# usage: build.sh <src-dir> <prefix> <obj-dir> [<jobs>]
#
#   <src-dir>  a tree fetched by fetch.sh (has src/ and dispatch/)
#   <prefix>   install prefix: include/dispatch/*.h, include/Block.h,
#              lib/libdispatch.a and lib/libBlocksRuntime.a
#   <obj-dir>  object and configuration directory, must be empty or absent
#
# The three arguments exist so a caller can keep each build in its own place;
# this script never deletes anything.

set -euo pipefail

if [ $# -lt 3 ] || [ $# -gt 4 ]; then
    echo "usage: $0 <src-dir> <prefix> <obj-dir> [<jobs>]" >&2
    exit 2
fi

SRC=$(cd "$1" && pwd)
PREFIX=$2
OBJ=$3
JOBS=${4:-}

for dir in "$PREFIX" "$OBJ"; do
    if [ -n "$(ls -A "$dir" 2>/dev/null)" ]; then
        echo "error: $dir is not empty; build into a new directory" >&2
        exit 1
    fi
done
mkdir -p "$PREFIX/lib" "$PREFIX/include" "$OBJ/config" "$OBJ/src" "$OBJ/src/event" "$OBJ/src/shims" \
    "$OBJ/src/BlocksRuntime"

if [ ! -d "$SRC/src" ] || [ ! -d "$SRC/dispatch" ]; then
    echo "error: $SRC is not a swift-corelibs-libdispatch tree (no src/ or dispatch/)" >&2
    exit 1
fi

if [ -z "$JOBS" ]; then
    JOBS=$(nproc 2>/dev/null || echo 2)
fi

CC=${CC:-clang}
AR=${AR:-}
if [ -z "$AR" ]; then
    for candidate in llvm-ar-21 llvm-ar; do
        if command -v "$candidate" >/dev/null 2>&1; then
            AR=$candidate
            break
        fi
    done
fi
if [ -z "$AR" ]; then
    echo "error: no archiver found (set AR to llvm-ar or llvm-ar-21)" >&2
    exit 1
fi

# The configuration header the tree's cmake step would generate. These are the
# answers for Linux/glibc on x86_64: an internal workqueue, thread-local
# storage, epoll, and POSIX semaphores. config_ac.h is also the file
# src/init.c includes, so it must be found through -I$OBJ.
cat >"$OBJ/config/config_ac.h" <<'HEADER'
/* Written by Tools/toolchain/libdispatch/build.sh; do not edit. */
#define DISPATCH_USE_INTERNAL_WORKQUEUE 1
#define DISPATCH_USE_THREAD_LOCAL_STORAGE 1
#define HAVE_DECL_CLOCK_MONOTONIC 1
#define HAVE_DECL_CLOCK_REALTIME 0
#define HAVE_DECL_CLOCK_UPTIME 0
#define HAVE_DECL_CLOCK_UPTIME_FAST 0
#define HAVE_CLOCK_MONOTONIC_COARSE 1
#define HAVE_DECL_FD_COPY 0
#define HAVE_DECL_NOTE_LOWAT 0
#define HAVE_DECL_NOTE_NONE 0
#define HAVE_DECL_NOTE_REAP 0
#define HAVE_DECL_NOTE_REVOKE 0
#define HAVE_DECL_NOTE_SIGNAL 0
#define HAVE_DECL_POSIX_SPAWN_START_SUSPENDED 0
#define HAVE_DECL_PROGRAM_INVOCATION_SHORT_NAME 1
#define HAVE_DECL_SIGEMT 0
#define HAVE_DECL_VQ_DESIRED_DISK 0
#define HAVE_DECL_VQ_NEARLOWDISK 0
#define HAVE_DECL_VQ_QUOTA 0
#define HAVE_DECL_VQ_UPDATE 0
#define HAVE_DECL_VQ_VERYLOWDISK 0
#define HAVE_DECL_VQ_FREE_SPACE_CHANGE 0
#define HAVE_DLFCN_H 1
#define HAVE_FCNTL_H 1
#define HAVE_GETPROGNAME 0
#define HAVE_INTTYPES_H 1
#define HAVE_MEMORY_H 1
#define HAVE_NORETURN_BUILTIN_TRAP 1
#define HAVE_POSIX_FADVISE 1
#define HAVE_POSIX_SPAWNP 1
#define HAVE_PTHREAD_KEY_INIT_NP 0
#define HAVE_PTHREAD_ATTR_SETCPUPERCENT_NP 0
#define HAVE_PTHREAD_MAIN_NP 0
#define HAVE_PTHREAD_YIELD_NP 0
#define HAVE_PTHREAD_NP_H 0
#define HAVE_PTHREAD_WORKQUEUES 0
#define HAVE_PTHREAD_WORKQUEUE_H 0
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRINGS_H 1
#define HAVE_STRING_H 1
#define HAVE_STRLCPY 0
#define HAVE_SYSCONF 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE__PTHREAD_WORKQUEUE_INIT 0
#define HAVE_PTHREAD_SETNAME_NP 1
#define HAVE_PTHREAD_GETNAME_NP 1
#define HAVE_PTHREAD_SET_NAME_NP 0
#define HAVE_PTHREAD_GET_NAME_NP 0
#define USE_LIBDISPATCH_INIT_CONSTRUCTOR 1
#define USE_POSIX_SEM 1
#define _GNU_SOURCE 1
#define VERSION "1.3"
HEADER

# <tree>/dispatch is deliberately NOT on the include path: libdispatch ships its
# own <semaphore.h>-style names there and picking them up breaks the compile.
INCLUDES=(-I"$OBJ" -I"$SRC" -I"$SRC/src" -I"$SRC/src/BlocksRuntime" -I"$SRC/private")
# The prefix maps keep the source and object paths out of the objects (the
# library's assertions name their file), so the ld64 that links them has the
# same bytes wherever it is built (Tools/toolchain/ld64.sh --verify).
OBJ_REAL=$(cd "$OBJ" && pwd -P)
MAPS=("-ffile-prefix-map=$SRC=/libdispatch" "-ffile-prefix-map=$OBJ_REAL=/obj" "-ffile-prefix-map=$OBJ=/obj")
CFLAGS=(-c -std=gnu11 -D_GNU_SOURCE -Ddispatch_STATIC -fblocks -fPIC -O2 -g0 -w "${MAPS[@]}")
CXXFLAGS=(-c -std=gnu++17 -D_GNU_SOURCE -Ddispatch_STATIC -fblocks -fPIC -O2 -g0 -w -fno-exceptions "${MAPS[@]}")

csources=(
    src/allocator.c src/apply.c src/benchmark.c src/data.c src/init.c
    src/introspection.c src/io.c src/mach.c src/object.c src/once.c
    src/queue.c src/semaphore.c src/source.c src/time.c src/transform.c
    src/voucher.c src/shims.c src/shims/lock.c src/shims/yield.c
    src/event/event.c src/event/event_epoll.c src/event/event_kevent.c
    src/event/workqueue.c
)
cxxsources=(src/block.cpp)

compile_one() {
    local rel=$1
    local out="$OBJ/${rel%.*}.o"
    case $rel in
        *.cpp) "$CC" "${CXXFLAGS[@]}" "${INCLUDES[@]}" -o "$out" "$SRC/$rel" ;;
        *) "$CC" "${CFLAGS[@]}" "${INCLUDES[@]}" -o "$out" "$SRC/$rel" ;;
    esac
    printf '%s\n' "$out"
}

# Compile in parallel, but keep the object list in a fixed order for the archive.
pids=()
outs=()
run=0
for rel in "${csources[@]}" "${cxxsources[@]}"; do
    outs+=("$OBJ/${rel%.*}.o")
    compile_one "$rel" >"$OBJ/${rel##*/}.log" 2>&1 &
    pids+=($!)
    run=$((run + 1))
    if [ "$run" -ge "$JOBS" ]; then
        for pid in "${pids[@]}"; do
            if ! wait "$pid"; then
                echo "error: a compile failed; see $OBJ/*.log" >&2
                grep -l . "$OBJ"/*.log 2>/dev/null | head -1 | xargs -r cat >&2
                exit 1
            fi
        done
        pids=()
        run=0
    fi
done
for pid in "${pids[@]}"; do
    if ! wait "$pid"; then
        echo "error: a compile failed; see $OBJ/*.log" >&2
        exit 1
    fi
done

# D: no timestamps, uids or modes in the archive, so a rebuild elsewhere
# (ld64.sh --verify) produces the same bytes.
"$AR" rcsD "$PREFIX/lib/libdispatch.a" "${outs[@]}"

# The blocks runtime (_Block_copy, _NSConcreteStackBlock, ...) that every
# -fblocks object refers to. It is the tree's own src/BlocksRuntime, built as
# the tree's cmake does: two C files, its directory on the include path. The
# CI image carries no libblocksruntime package, so the copy built here is the
# one ld64 links.
blocks=()
for rel in src/BlocksRuntime/data.c src/BlocksRuntime/runtime.c; do
    out="$OBJ/${rel%.*}.o"
    "$CC" "${CFLAGS[@]}" -I"$OBJ" -I"$SRC/src/BlocksRuntime" -o "$out" "$SRC/$rel"
    blocks+=("$out")
done
"$AR" rcsD "$PREFIX/lib/libBlocksRuntime.a" "${blocks[@]}"
cp "$SRC/src/BlocksRuntime/Block.h" "$PREFIX/include/Block.h"

mkdir -p "$PREFIX/include/dispatch" "$PREFIX/include/os"
cp "$SRC"/dispatch/*.h "$PREFIX/include/dispatch/"
# dispatch.h includes <os/generic_unix_base.h>, so the os/ headers ship too.
cp "$SRC"/os/*.h "$PREFIX/include/os/"

echo "libdispatch: $(printf '%s\n' "${outs[@]}" | wc -l) object(s) -> $PREFIX/lib/libdispatch.a"
echo "libdispatch: ${#blocks[@]} object(s) -> $PREFIX/lib/libBlocksRuntime.a"
