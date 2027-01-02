#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Transactions in libxpc on the host: the library's sources with the models of libdispatch,
# the blocks runtime, launchd and Mach of Tests/host/libxpc_behaviour, and with a model of how
# the kernel tracks busy processes (kernel.c, played.c). Built with AddressSanitizer and
# UndefinedBehaviorSanitizer, with ThreadSanitizer, and optimised, in a new directory.
#
# BLOCKS_CC (clang) compiles the library, CC the model of the kernel. LIBXPC_DIR names another
# copy of Libraries/libxpc. Arguments go to the program: the name of one case.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "libxpc_transaction: SKIP: the Mach model builds on Linux only"
	exit 0
fi
mkdir -p "$root/.scratch/libxpc_transaction"
dir=$(mktemp -d "$root/.scratch/libxpc_transaction/run.XXXXXX")
cc=${CC:-clang}
blocks_cc=${BLOCKS_CC:-clang}
libxpc=${LIBXPC_DIR:-$root/Libraries/libxpc}
model=$root/Tests/host/libxpc_behaviour

mkdir -p "$dir/include/servers" "$dir/include/os"
cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$dir/include/servers/"
cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$dir/include/"
cp "$root/Manifests/liblaunch-headers/include/"vproc*.h "$dir/include/"
cp "$root/Manifests/libsystem_darwin/include/os/transaction_private.h" "$dir/include/os/"
mkdir -p "$dir/include/sys"
cp "$root/Manifests/liblaunch-headers/include/"{vproc,vproc_priv,reboot2}.h "$dir/include/"
cp "$root/Tests/host/shutdown_cmds/include/sys/reboot.h" "$dir/include/sys/"

warnings=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE)
includes=(-I"$here/include" -I"$model/include" -I"$dir/include" -I"$libxpc/src"
	-I"$libxpc/include" -I"$model" -I"$here")

# build <name> <compiler of the kernel's model> <flags...>
build() {
	local name=$1 compiler=$2 file object
	local -a objects=() names
	shift 2
	"$compiler" "${warnings[@]}" "$@" -I"$here" -c -o "$dir/$name-kernel.o" "$here/kernel.c"
	objects+=("$dir/$name-kernel.o")
	for file in "$libxpc"/src/*.c "$model"/{mach,dispatch,dyld,launchd}.c "$here"/{played,check}.c; do
		object=$dir/$name-$(basename "$file" .c).o
		names=()
		case $file in
		"$libxpc"/*)
			names=(-Dpthread_create=task_thread_create -Ddlopen=model_dlopen
				-Ddlsym=model_dlsym -Dmalloc=played_malloc -Dcalloc=played_calloc
				-Drealloc=played_realloc -Dstrdup=played_strdup -Dfree=played_free
				-include "$here/played.h")
			;;
		esac
		case $file in
		*/src/transaction.c)
			names+=(-Dnanosleep=played_nanosleep -D_exit=played_exit
				-Dmach_msg=played_mach_msg
				-Ddispatch_semaphore_create=played_object_create)
			;;
		esac
		"$blocks_cc" "${warnings[@]}" -fblocks "$@" "${names[@]}" "${includes[@]}" \
			-c -o "$object" "$file"
		objects+=("$object")
	done
	"$blocks_cc" "$@" -o "$dir/$name" "${objects[@]}" -lpthread
	"$dir/$name" "${arguments[@]}"
}

arguments=("$@")
export ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1
# Cases start threads in a child, and hundreds of processes end while threads run.
export TSAN_OPTIONS=halt_on_error=1:die_after_fork=0:atexit_sleep_ms=0
build asan "$blocks_cc" -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
	-fno-sanitize-recover=undefined
if printf 'int main(void) { return 0; }\n' |
	"$blocks_cc" -x c -fsanitize=thread -o "$dir/probe" - >/dev/null 2>&1; then
	build tsan "$blocks_cc" -O1 -g -fsanitize=thread
else
	echo "libxpc_transaction: PARTIAL SKIP tsan: $blocks_cc links no ThreadSanitizer runtime here"
fi
build opt "$cc" -O2
echo "libxpc_transaction: all builds passed"
