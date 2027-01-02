#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The sockets of launchd's jobs: the property list, sockets.c in the runtime over the fake
# platform, launchd_sockets as a process with real sockets, helper.c with real processes,
# all of them together, and launch_activate_socket of libxpc. Built into a fresh directory
# under .scratch/launchd_sockets/, once with AddressSanitizer and
# UndefinedBehaviorSanitizer and once optimised without them.
#
# Sockets of other accounts need root. SUITE_SUDO=1 takes it with sudo, as CI does.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_sockets"
	dir=$(mktemp -d "$root/.scratch/launchd_sockets/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
fake="$root/Tests/host/launchd"
xpc="$root/Libraries/libxpc"
# demand.c is not here: demand_stub.c stands for it.
files=()
for name in map hash timer plist log service domain runtime process usage spawn jobwire endpoint \
	target access environment overrides manage store control control_wire calendar watch \
	activity events sockets sockets_wire helper shutdown transaction coalition exits; do
	files+=("$src/$name.c")
done
files+=("$fake/fake_platform.c")
for name in main demand_stub wire_check parse_check engine_check program_check place_check helper_check; do
	files+=("$here/$name.c")
done
warnings=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow)
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1

mkdir -p "$dir/include/servers"
cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$dir/include/servers/"
cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$dir/include/"

as_root=()
if [ "$(id -u)" -ne 0 ] && [ "${SUITE_SUDO:-0}" = 1 ]; then
	as_root=(sudo -n)
fi

check()
{
	local name=$1 place
	shift
	mkdir "$dir/$name"
	"$cc" "${warnings[@]}" "$@" -I"$src" -o "$dir/$name/launchd_sockets" \
		"$src/launchd_sockets.c" "$src/sockets_wire.c" "$here/inspected.c"
	"$cc" "${warnings[@]}" -o "$dir/$name/helper_echo" "$here/helper_echo.c"
	"$cc" "${warnings[@]}" "$@" -I"$here/include" -I"$src" -I"$fake" -I"$here" \
		-DHELPER_DIRECTORY="\"$dir/$name/\"" -o "$dir/check-$name" "${files[@]}"
	"$cc" "${warnings[@]}" "$@" -I"$here/include" -I"$src" -o "$dir/messages-$name" \
		"$here/message_check.c" "$src/map.c" "$src/hash.c"
	"$dir/messages-$name"
	# A path of a socket has 103 bytes, and another account must get to it.
	place=$(${as_root[@]+"${as_root[@]}"} mktemp -d "${TMPDIR:-/tmp}/sockets.XXXXXX")
	${as_root[@]+"${as_root[@]}"} env ASAN_OPTIONS="$ASAN_OPTIONS" UBSAN_OPTIONS="$UBSAN_OPTIONS" \
		"$dir/check-$name" "$dir/$name/launchd_sockets" "$place"
	"$cc" "${warnings[@]}" "$@" -I"$here/libxpc" -I"$here" \
		-I"$root/Tests/host/libxpc_behaviour/include" -I"$dir/include" -I"$xpc/src" \
		-I"$xpc/include" -Dmalloc=test_malloc -c -o "$dir/launch-$name.o" "$xpc/src/launch.c"
	"$cc" "${warnings[@]}" "$@" -I"$here/libxpc" -I"$here" \
		-I"$root/Tests/host/libxpc_behaviour/include" -I"$dir/include" -I"$xpc/src" \
		-I"$xpc/include" -o "$dir/launch-$name" "$here/launch_check.c" "$dir/launch-$name.o"
	"$dir/launch-$name"
}

check asan "${sanitizers[@]}"
check opt -O2
echo "launchd_sockets: both builds passed"
