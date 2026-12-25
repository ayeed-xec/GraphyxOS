#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Libraries/libxpc on the host: its own sources, built against a model of Mach
# ports, libdispatch and the blocks runtime (mach.c, dispatch.c), exchanging
# messages between simulated tasks. Once with AddressSanitizer and
# UndefinedBehaviorSanitizer, once with ThreadSanitizer.
#
# LIBXPC_SRC names another source directory to test instead.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libxpc_behaviour.XXXXXX")}
library=${LIBXPC_SRC:-$root/Libraries/libxpc/src}
mkdir -p "$dir"

flags=(-std=gnu11 -O1 -g -fblocks -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE
	-I"$here/include" -I"$library" -I"$root/Libraries/libxpc/include")

# build <name> <sanitizer flags...>
build() {
	local name=$1 file object
	local -a objects=()
	shift
	for file in "$library"/*.c "$here"/*.c; do
		object=$dir/$name-$(basename "$file" .c).o
		case $file in
		"$library"/misc.c)
			# bootstrap_parent() and xpc_main() need a launchd; only the
			# error objects are wanted.
			clang "${flags[@]}" "$@" -Wno-unused -c -o "$object" "$file"
			;;
		"$library"/*)
			clang "${flags[@]}" "$@" -Dpthread_create=task_thread_create \
				-c -o "$object" "$file"
			;;
		*) clang "${flags[@]}" "$@" -c -o "$object" "$file" ;;
		esac
		objects+=("$object")
	done
	clang "$@" -o "$dir/$name" "${objects[@]}" -lpthread
}

if [ "$(uname -s)" != Linux ]; then
	# The model stands in for headers that a Mac has of its own.
	echo "libxpc_behaviour: SKIP: the Mach model builds on Linux only"
	exit 0
fi

# links <sanitizer>: whether clang has its runtime here
links() {
	printf 'int main(void) { return 0; }\n' |
		clang -x c "-fsanitize=$1" -o "$dir/probe-$1" - >/dev/null 2>&1
}

status=0
build check-asan -fsanitize=address,undefined -fno-sanitize-recover=undefined
ASAN_OPTIONS=detect_leaks=1 "$dir/check-asan" "" "$@" &
asan=$!
if links thread; then
	build check-tsan -fsanitize=thread
	TSAN_OPTIONS=halt_on_error=1 "$dir/check-tsan" " tsan" "$@" || status=1
elif [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
	echo "libxpc_behaviour: clang must link a ThreadSanitizer runtime here" >&2
	status=1
else
	echo "libxpc_behaviour: PARTIAL SKIP tsan: clang links no ThreadSanitizer runtime here"
fi
wait "$asan" || status=1
exit "$status"
