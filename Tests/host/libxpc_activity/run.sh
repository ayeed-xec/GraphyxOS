#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# XPC activities from end to end on the host: libxpc's sources with the models of
# libdispatch, the blocks runtime and Mach of Tests/host/libxpc_behaviour, and launchd's on
# the fake platform of Tests/host/launchd, joined by the bytes of the control protocol.
# Built with AddressSanitizer and UndefinedBehaviorSanitizer, with ThreadSanitizer, and
# optimised, in a new directory.
#
# BLOCKS_CC (clang) compiles the library, CC the sources of launchd. LIBXPC_DIR and
# LAUNCHD_SRC name other copies of Libraries/libxpc and Services/launchd/src.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "libxpc_activity: SKIP: the Mach model builds on Linux only"
	exit 0
fi
mkdir -p "$root/.scratch/libxpc_activity"
dir=$(mktemp -d "$root/.scratch/libxpc_activity/run.XXXXXX")
cc=${CC:-clang}
blocks_cc=${BLOCKS_CC:-clang}
libxpc=${LIBXPC_DIR:-$root/Libraries/libxpc}
launchd=${LAUNCHD_SRC:-$root/Services/launchd/src}
model=$root/Tests/host/libxpc_behaviour
fake=$root/Tests/host/launchd

mkdir -p "$dir/include/servers" "$dir/include/sys"
cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$dir/include/servers/"
cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$dir/include/"
cp "$root/Manifests/liblaunch-headers/include/"{vproc,vproc_priv,reboot2}.h "$dir/include/"
cp "$root/Tests/host/shutdown_cmds/include/sys/reboot.h" "$dir/include/sys/"

warnings=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE)
core=(map hash timer plist log service domain runtime process usage spawn jobwire endpoint target
	access environment overrides manage store control control_wire demand calendar watch sockets
	sockets_wire activity events shutdown transaction coalition exits)

# build <name> <compiler of launchd> <flags...>
build() {
	local name=$1 compiler=$2 file object
	local -a objects=() names
	shift 2
	for file in "${core[@]}"; do
		object=$dir/$name-launchd-$file.o
		"$compiler" "${warnings[@]}" "$@" -I"$launchd" -c -o "$object" "$launchd/$file.c"
		objects+=("$object")
	done
	for file in "$here/side.c" "$fake/fake_platform.c"; do
		object=$dir/$name-$(basename "$file" .c).o
		"$compiler" "${warnings[@]}" "$@" -I"$launchd" -I"$fake" -c -o "$object" "$file"
		objects+=("$object")
	done
	for file in "$libxpc"/src/*.c "$model"/{mach,dispatch,dyld,launchd}.c "$here/"{check,busy}.c; do
		[ "$file" != "$libxpc/src/transaction.c" ] || continue
		object=$dir/$name-xpc-$(basename "$file" .c).o
		names=()
		case $file in
		"$libxpc"/*)
			names=(-Dpthread_create=task_thread_create -Ddlopen=model_dlopen
				-Ddlsym=model_dlsym -Dmalloc=library_malloc -Dcalloc=library_calloc
				-Drealloc=library_realloc -Dstrdup=library_strdup)
			;;
		esac
		case $file in
		*/activity.c)
			names+=(-Dxpc_pipe_create_from_port=played_pipe_create
				-Dxpc_pipe_routine=played_pipe_routine -Dnanosleep=played_nanosleep)
			;;
		esac
		"$blocks_cc" "${warnings[@]}" -fblocks "$@" "${names[@]}" -I"$model/include" \
			-I"$dir/include" -I"$libxpc/src" -I"$libxpc/include" -I"$model" -I"$here" \
			-c -o "$object" "$file"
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
else
	echo "libxpc_activity: PARTIAL SKIP tsan: $blocks_cc links no ThreadSanitizer runtime here"
fi
build opt "$cc" -O2
echo "libxpc_activity: all builds passed"
