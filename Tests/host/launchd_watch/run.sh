#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The watched paths of launchd: watch_paths.c on a file system in memory that changes between
# any two of its steps, watch.c on launchd's fake platform, the two with each other, and
# launchd_watch as a process on real files, with inotify in the place of kqueue. Built into a
# fresh directory under .scratch/launchd_watch/, once with AddressSanitizer and
# UndefinedBehaviorSanitizer and once optimised without them.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "launchd_watch: SKIP: the suite runs on Linux only"
	exit 77
fi
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_watch"
	dir=$(mktemp -d "$root/.scratch/launchd_watch/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
launchd="$root/Tests/host/launchd"
common=("$src/watch_paths.c" "$src/map.c" "$src/hash.c" "$src/timer.c")
program=("${common[@]}" "$src/launchd_watch.c" "$here/linux/kqueue.c")
files=("${common[@]}" "$src/watch.c" "$src/log.c" "$src/endpoint.c" "$launchd/fake_platform.c"
	"$here/main.c" "$here/files.c" "$here/paths_check.c" "$here/model_check.c"
	"$here/side_check.c" "$here/both_check.c" "$here/program_check.c")
warnings=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -I"$src" -I"$here" -I"$launchd")
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1

# A user without rights has to come to the files.
chmod 755 "$dir"

check()
{
	local name=$1
	shift
	mkdir "$dir/$name"
	"$cc" "${warnings[@]}" "$@" -I"$here/linux" -include "$here/linux/mac.h" \
		-o "$dir/launchd_watch-$name" "${program[@]}"
	"$cc" "${warnings[@]}" "$@" -DWATCH_ID_MAX=100000u -o "$dir/check-$name" "${files[@]}"
	"$dir/check-$name" "$dir/launchd_watch-$name" "$dir/$name"
}

check asan "${sanitizers[@]}"
check opt -O2
echo "launchd_watch: both builds passed"
