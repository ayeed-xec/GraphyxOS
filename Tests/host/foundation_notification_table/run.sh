#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The table of NSNotificationCenter (Frameworks/Foundation/src/NotificationTable.c) on any
# host, under ASan and UBSan with the leak check on, and once more under TSan where the host
# has it. The table is built with its allocator renamed, so that table.c can count what is
# allocated and make each allocation fail. Each run builds in a fresh directory.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
src="$root/Frameworks/Foundation/src"
if [ -n "${BUILD_DIR:-}" ]; then
	mkdir -p "$BUILD_DIR"
	dir=$(mktemp -d "$BUILD_DIR/run.XXXXXX")
else
	mkdir -p "$root/.scratch/foundation_notification_table"
	dir=$(mktemp -d "$root/.scratch/foundation_notification_table/run.XXXXXX")
fi

export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export ASAN_OPTIONS=abort_on_error=1
export TSAN_OPTIONS=halt_on_error=1

cc=${SANITIZE_CC:-}
if [ -z "$cc" ]; then
	for candidate in clang gcc; do
		command -v "$candidate" >/dev/null 2>&1 || continue
		if printf 'int main(void) { return 0; }\n' |
			"$candidate" -x c -fsanitize=address,undefined -o "$dir/sanprobe" - >/dev/null 2>&1; then
			cc=$candidate
			break
		fi
	done
fi
if [ -z "$cc" ]; then
	echo "foundation_notification_table: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi

flags=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -I"$src" -I"$root/Manifests/libSystem/include"
	-fno-omit-frame-pointer -pthread)
hooks=(-Dmalloc=hookMalloc -Dcalloc=hookCalloc -Dfree=hookFree)

build() {
	# $1: name of the program, the rest: sanitizer flags
	local name=$1
	shift
	"$cc" "${flags[@]}" "$@" "${hooks[@]}" -c "$src/NotificationTable.c" -o "$dir/$name-table.o"
	"$cc" "${flags[@]}" "$@" -c "$here/table.c" -o "$dir/$name-test.o"
	"$cc" "${flags[@]}" "$@" "$dir/$name-table.o" "$dir/$name-test.o" -o "$dir/$name"
}

if printf 'int main(void) { return 0; }\n' |
	"$cc" -x c -fsanitize=thread -o "$dir/tsanprobe" - >/dev/null 2>&1 && "$dir/tsanprobe"; then
	build threads -fsanitize=thread
	"$dir/threads" "${THREAD_ROUNDS:-20000}" threads
else
	echo "foundation_notification_table: PARTIAL SKIP threads: no TSan runtime on this host"
fi

build table -fsanitize=address,undefined -fno-sanitize-recover=all
# The verdict of test.toml is the line table.c prints last.
"$dir/table" "${ROUNDS:-200000}"
