#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Commands/launchctl. check: every command against a launchd of the suite's own,
# reading property lists, allocations that fail, and random replies. xpc_check: the
# transport and the translation from XPC, with the sources of Libraries/libxpc and the
# model of Mach ports of Tests/host/libxpc_behaviour. Each is built twice, with
# AddressSanitizer and UndefinedBehaviorSanitizer and optimised, in a new directory.
#
# CC is the compiler of check; BLOCKS_CC (clang) that of xpc_check, as in
# libxpc_behaviour. LAUNCHD_SRC, LIBXPC_DIR and LAUNCHCTL_SRC name other copies of
# Services/launchd/src, Libraries/libxpc and Commands/launchctl/src. FUZZ_ROUNDS and
# FUZZ_SEED set the random part.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchctl"
	dir=$(mktemp -d "$root/.scratch/launchctl/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}
blocks_cc=${BLOCKS_CC:-clang}
launchd=${LAUNCHD_SRC:-$root/Services/launchd/src}
libxpc=${LIBXPC_DIR:-$root/Libraries/libxpc}
src=${LAUNCHCTL_SRC:-$root/Commands/launchctl/src}
model=$root/Tests/host/libxpc_behaviour

warnings=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE)
sanitize=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
core=(commands errors files load output parse print request value)

# build <name> <flags...>: check, whose allocations can be made to fail
build() {
	local name=$1 file
	local -a objects=()
	shift
	for file in "${core[@]}"; do
		"$cc" "${warnings[@]}" "$@" -I"$launchd" -include "$here/allocations.h" \
			-c -o "$dir/$name-$file.o" "$src/$file.c"
		objects+=("$dir/$name-$file.o")
	done
	"$cc" "${warnings[@]}" "$@" -I"$launchd" -I"$src" -I"$here" -o "$dir/$name" \
		"${objects[@]}" "$launchd/target.c" "$here/check.c" "$here/files_check.c"
}

# build_xpc <name> <flags...>
build_xpc() {
	local name=$1 file
	local -a objects=() files=()
	shift
	for file in "$libxpc"/src/*.c; do
		"$blocks_cc" "${warnings[@]}" -fblocks "$@" -Dpthread_create=task_thread_create \
			-Ddlopen=model_dlopen -Ddlsym=model_dlsym -Dmalloc=library_malloc \
			-Dcalloc=library_calloc -Drealloc=library_realloc \
			-Dstrdup=library_strdup -I"$model/include" -I"$dir/include" \
			-I"$libxpc/src" -I"$libxpc/include" \
			-c -o "$dir/$name-lib-$(basename "$file" .c).o" "$file"
		objects+=("$dir/$name-lib-$(basename "$file" .c).o")
	done
	for file in "${core[@]}" transport xpc_values; do
		files+=("$src/$file.c")
	done
	"$blocks_cc" "${warnings[@]}" -fblocks "$@" -I"$model/include" -I"$dir/include" \
		-I"$libxpc/src" -I"$libxpc/include" -I"$model" -I"$launchd" -I"$src" \
		-o "$dir/$name" "${objects[@]}" "${files[@]}" "$launchd/target.c" \
		"$model/mach.c" "$model/dispatch.c" "$model/dyld.c" "$model/launchd.c" \
		"$here/xpc_check.c" -lpthread
}

export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1
mkdir "$dir/files-asan" "$dir/files-opt"
build check-asan "${sanitize[@]}"
"$dir/check-asan" "$dir/files-asan"
build check-opt -O2
"$dir/check-opt" "$dir/files-opt"

if [ "$(uname -s)" = Linux ]; then
	mkdir -p "$dir/include/servers" "$dir/include/sys"
	cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$dir/include/servers/"
	cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$dir/include/"
	cp "$root/Manifests/liblaunch-headers/include/"{vproc,vproc_priv,reboot2}.h "$dir/include/"
	cp "$root/Tests/host/shutdown_cmds/include/sys/reboot.h" "$dir/include/sys/"
	build_xpc xpc-asan "${sanitize[@]}"
	"$dir/xpc-asan"
	build_xpc xpc-opt -O2
	"$dir/xpc-opt"
else
	echo "launchctl: PARTIAL SKIP xpc: the Mach model builds on Linux only"
fi
echo "launchctl: both builds passed"
