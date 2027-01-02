#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Event streams in libxpc on the host: the library's sources with the models of libdispatch,
# the blocks runtime and Mach of Tests/host/libxpc_behaviour, and a played launchd (side.c)
# that answers the requests of Docs/spec/launchd.md, "Event streams". Built with
# AddressSanitizer and UndefinedBehaviorSanitizer, with ThreadSanitizer, and optimised.
#
# BUILD_DIR names the directory to build in; without it a new one is made. BLOCKS_CC (clang)
# compiles the library and what calls it: the interface is made of Blocks. CC compiles the
# rest. LIBXPC_DIR names another copy of Libraries/libxpc.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "libxpc_events: SKIP: the Mach model builds on Linux only"
	exit 0
fi
if [ -n "${BUILD_DIR:-}" ]; then
	dir=$BUILD_DIR
	mkdir -p "$dir"
else
	mkdir -p "$root/.scratch/libxpc_events"
	dir=$(mktemp -d "$root/.scratch/libxpc_events/run.XXXXXX")
fi
cc=${CC:-clang}
blocks_cc=${BLOCKS_CC:-clang}
libxpc=${LIBXPC_DIR:-$root/Libraries/libxpc}
model=$root/Tests/host/libxpc_behaviour
# The count of transactions that the suite of the activities has.
activity=$root/Tests/host/libxpc_activity

mkdir -p "$dir/include/servers" "$dir/include/sys"
cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$dir/include/servers/"
cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$dir/include/"
cp "$root/Manifests/liblaunch-headers/include/"{vproc,vproc_priv,reboot2}.h "$dir/include/"
cp "$root/Tests/host/shutdown_cmds/include/sys/reboot.h" "$dir/include/sys/"

warnings=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE)

# build <name> <compiler of what needs no Blocks> <flags...>
build() {
	local name=$1 compiler=$2 file object
	local -a objects=() names
	shift 2
	object=$dir/$name-counted.o
	"$compiler" "${warnings[@]}" "$@" -I"$model" -I"$model/include" -I"$here" -c -o "$object" \
		"$here/counted.c"
	objects+=("$object")
	for file in "$libxpc"/src/*.c "$model"/{mach,dispatch,dyld,launchd}.c "$activity/busy.c" \
		"$here/"{check,side}.c; do
		[ "$file" != "$libxpc/src/transaction.c" ] || continue
		object=$dir/$name-$(basename "$file" .c).o
		names=()
		case $file in
		"$libxpc"/*)
			names=(-Dpthread_create=task_thread_create -Ddlopen=model_dlopen
				-Ddlsym=model_dlsym -Dmalloc=counted_malloc -Dcalloc=counted_calloc
				-Drealloc=counted_realloc -Dstrdup=counted_strdup -Dfree=counted_free
				-Dposix_memalign=counted_posix_memalign)
			;;
		esac
		case $file in
		*/src/events.c)
			names+=(-Dxpc_pipe_create_from_port=played_pipe_create
				-Dxpc_pipe_routine=played_pipe_routine -Dnanosleep=played_nanosleep)
			;;
		esac
		"$blocks_cc" "${warnings[@]}" -fblocks "$@" "${names[@]}" -I"$model/include" \
			-I"$dir/include" -I"$libxpc/src" -I"$libxpc/include" -I"$model" -I"$activity" \
			-I"$here" -c -o "$object" "$file"
		objects+=("$object")
	done
	"$blocks_cc" "$@" -o "$dir/$name" "${objects[@]}" -lpthread
	"$dir/$name"
}

export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1
# test_fork starts threads in the child.
export TSAN_OPTIONS=halt_on_error=1:die_after_fork=0
build asan "$blocks_cc" -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
	-fno-sanitize-recover=undefined
if printf 'int main(void) { return 0; }\n' |
	"$blocks_cc" -x c -fsanitize=thread -o "$dir/probe" - >/dev/null 2>&1; then
	build tsan "$blocks_cc" -O1 -g -fsanitize=thread
elif [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
	echo "libxpc_events: $blocks_cc must link a ThreadSanitizer runtime here" >&2
	exit 1
else
	echo "libxpc_events: PARTIAL SKIP tsan: $blocks_cc links no ThreadSanitizer runtime here"
fi
build opt "$cc" -O2
echo "libxpc_events: all builds passed"
