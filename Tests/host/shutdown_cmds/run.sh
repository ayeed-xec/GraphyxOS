#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# shutdown and reboot. check: the two programs of Commands/system_cmds with the patches of
# Manifests/system_cmds, where fakes.h gives another name to each call that would touch
# this machine; before it runs, the objects are looked through for the real names.
# reboot3: Libraries/libxpc/src/reboot.c in the real library against every answer of
# launchd. Each is built twice, with AddressSanitizer and UndefinedBehaviorSanitizer and
# optimised, in a new directory.
#
# CC is the compiler of check; BLOCKS_CC (clang) that of reboot3. LIBXPC_DIR,
# SYSTEM_CMDS_DIR and SYSTEM_CMDS_PATCHES name other copies of Libraries/libxpc,
# Commands/system_cmds and Manifests/system_cmds/patches.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "shutdown_cmds: SKIP: the models of the headers are for Linux only"
	exit 0
fi
mkdir -p "$root/.scratch/shutdown_cmds"
dir=$(mktemp -d "$root/.scratch/shutdown_cmds/run.XXXXXX")
cc=${CC:-clang}
blocks_cc=${BLOCKS_CC:-clang}
libxpc=${LIBXPC_DIR:-$root/Libraries/libxpc}
commands=${SYSTEM_CMDS_DIR:-$root/Commands/system_cmds}
patches=${SYSTEM_CMDS_PATCHES:-$root/Manifests/system_cmds/patches}
model=$root/Tests/host/libxpc_behaviour
headers=$root/Manifests/liblaunch-headers/include

warnings=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE)
sanitize=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)

# The model has xnu's numbers.
while read -r define name value; do
	case "$define $name" in
	"#define RB_"*)
		grep -Eq "^#define ${name}[[:space:]]+${value}([[:space:]]|\$)" \
			"$root/Kernel/xnu/bsd/sys/reboot.h" ||
			{ echo "error: $name is not $value in xnu's <sys/reboot.h>" >&2; exit 1; }
		;;
	esac
done <"$here/include/sys/reboot.h"

# The sources as they are built, patched by the program that forge runs.
mkdir -p "$dir/src" "$dir/nologin-asan" "$dir/nologin-opt"
cp -R "$commands/reboot" "$commands/shutdown" "$dir/src/"
"$blocks_cc" -std=gnu11 -O1 -o "$dir/patchseries" "$root/Manifests/mig/patchseries.c"
while IFS= read -r name || [ -n "$name" ]; do
	case $name in
	'' | '#'*) continue ;;
	esac
	(cd "$dir/src" && "$dir/patchseries" -p1 "$patches/$name")
done <"$patches/series"

# Symbols are read with LLVM's tool, as binutils is not used here (ADR-17).
symbols=
for candidate in "$(command -v llvm-nm || true)" "$(command -v llvm-nm-18 || true)" \
	/usr/lib/llvm-*/bin/llvm-nm; do
	if [ -z "$symbols" ] && [ -x "$candidate" ]; then
		symbols=$candidate
	fi
done
if [ -z "$symbols" ]; then
	# Without that check nothing here is worth the risk of running it.
	echo "shutdown_cmds: SKIP: no llvm-nm to see that the test cannot reach reboot(2)"
	[ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" != 1 ] || exit 1
	exit 77
fi

# imports_none <file> <name...>: that the file takes none of the names from elsewhere
imports_none() {
	local file=$1 name symbol
	local -a list=()
	shift
	while read -r _ symbol; do
		list+=("${symbol%%@*}")
	done < <("$symbols" -u "$file")
	[ "${#list[@]}" -gt 0 ] || { echo "error: no symbols in $file" >&2; exit 1; }
	for symbol in "${list[@]}"; do
		for name in "$@"; do
			if [ "$symbol" = "$name" ]; then
				echo "error: $file imports $name" >&2
				exit 1
			fi
		done
	done
}

touches=(reboot kill killpg popen system fork vfork execl execle execlp execv execve execvp
	posix_spawn posix_spawnp sync syncfs syscall syslog openlog setpriority setsid
	pututxline alarm sleep nanosleep usleep)

# build <name> <flags...>: check
build() {
	local name=$1 file
	local -a names
	shift
	# getopt is that of Libc: glibc's takes no lone "-".
	names=(-Dgetopt=bsd_getopt -Doptind=bsd_optind -Dopterr=bsd_opterr -Doptopt=bsd_optopt
		-Doptreset=bsd_optreset -Doptarg=bsd_optarg "-D__FBSDID(x)=" -D__DARWIN_UNIX03=1)
	"$cc" -std=gnu11 -D_GNU_SOURCE "$@" "${names[@]}" -I"$here/include" \
		-c -o "$dir/$name-getopt.o" "$root/Libraries/Libc/stdlib/FreeBSD/getopt.c"
	for file in reboot shutdown; do
		# Apple's sources: no warnings of ours.
		"$cc" -std=gnu11 -D_GNU_SOURCE "$@" -w -I"$here" -I"$here/include" -I"$headers" \
			-I"$dir/src" -I"$dir/src/$file" \
			-c -o "$dir/$name-$file.o" "$here/${file}_program.c"
		imports_none "$dir/$name-$file.o" "${touches[@]}"
	done
	"$cc" "${warnings[@]}" "$@" -I"$here/include" -I"$headers" \
		-c -o "$dir/$name-check.o" "$here/check.c"
	imports_none "$dir/$name-check.o" reboot kill killpg popen system sync syscall
	"$cc" "$@" -o "$dir/$name" "$dir/$name"-{check,reboot,shutdown,getopt}.o
	imports_none "$dir/$name" reboot
}

# build_reboot3 <name> <flags...>
build_reboot3() {
	local name=$1 file object
	local -a objects=() names
	shift
	for file in "$libxpc"/src/*.c "$model"/{mach,dispatch,dyld,launchd}.c "$here/reboot3_check.c"; do
		object=$dir/$name-$(basename "$file" .c)-$(basename "$(dirname "$file")").o
		names=()
		case $file in
		"$libxpc"/*)
			names=(-Dpthread_create=task_thread_create -Ddlopen=model_dlopen
				-Ddlsym=model_dlsym -Dmalloc=library_malloc -Dcalloc=library_calloc
				-Drealloc=library_realloc -Dstrdup=library_strdup)
			;;
		esac
		case $file in
		*/reboot.c)
			names+=(-Dxpc_pipe_create_from_port=played_pipe_create
				-Dxpc_pipe_routine=played_pipe_routine -Dnanosleep=played_nanosleep)
			;;
		esac
		"$blocks_cc" "${warnings[@]}" -fblocks "$@" "${names[@]}" -I"$model/include" \
			-I"$dir/include" -I"$libxpc/src" -I"$libxpc/include" -I"$model" \
			-c -o "$object" "$file"
		objects+=("$object")
	done
	"$blocks_cc" "$@" -o "$dir/$name" "${objects[@]}" -lpthread
	imports_none "$dir/$name" reboot
}

export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1
build check-asan "${sanitize[@]}"
"$dir/check-asan" "$dir/nologin-asan"
build check-opt -O2
"$dir/check-opt" "$dir/nologin-opt"

mkdir -p "$dir/include/servers" "$dir/include/sys"
cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$dir/include/servers/"
cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$dir/include/"
cp "$headers"/{vproc,vproc_priv,reboot2}.h "$dir/include/"
cp "$here/include/sys/reboot.h" "$dir/include/sys/"
build_reboot3 reboot3-asan "${sanitize[@]}"
"$dir/reboot3-asan"
build_reboot3 reboot3-opt -O2
"$dir/reboot3-opt"
echo "shutdown_cmds: all builds passed"
