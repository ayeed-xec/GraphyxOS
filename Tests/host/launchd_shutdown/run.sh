#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# shutdown.c with a model of jobs, processes and the helper, and launchd_unmount.c and
# unmount_plan.c with a model of mounts. The program has no real system call to unmount in a
# build for this system: it does not link without those of the test. Built into a fresh
# directory under .scratch/launchd_shutdown/, once with AddressSanitizer and
# UndefinedBehaviorSanitizer and once optimised without them.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_shutdown"
	dir=$(mktemp -d "$root/.scratch/launchd_shutdown/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
warnings=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -I"$src" -I"$here")
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1

check()
{
	local name=$1
	shift
	"$cc" "${warnings[@]}" "$@" -o "$dir/states-$name" "$src/shutdown.c" "$src/timer.c" \
		"$src/log.c" "$here/states_check.c"
	"$dir/states-$name"
	"$cc" "${warnings[@]}" "$@" -Dmain=launchd_unmount_main \
		-Dmalloc=test_malloc -Dfree=test_free -c -o "$dir/program-$name.o" \
		"$src/launchd_unmount.c"
	"$cc" "${warnings[@]}" "$@" -o "$dir/unmount-$name" "$src/unmount_plan.c" \
		"$dir/program-$name.o" "$here/unmount_check.c"
	"$dir/unmount-$name"
}

check asan "${sanitizers[@]}"
check opt -O2
echo "launchd_shutdown: both builds passed"
