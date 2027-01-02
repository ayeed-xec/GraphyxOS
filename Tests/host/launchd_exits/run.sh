#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What is left of a job: its coalition (Services/launchd/src/coalition.c) and the record of its
# exit (exits.c), over a kernel and a clock in memory; and posix.c, built for this machine with
# the headers in include/, over a model of the system calls: nothing is signalled, reaped or
# rebooted. Built with AddressSanitizer and UndefinedBehaviorSanitizer, and optimised without.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_exits"
	dir=$(mktemp -d "$root/.scratch/launchd_exits/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
flags=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -I"$src" -I"$here/include"
	-I"$root/Tests/host/launchd/mach_stub")
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
files=("$here/main.c" "$here/exits_check.c" "$here/coalition_check.c" "$here/posix_check.c"
	"$here/others.c" "$src/coalition.c" "$src/exits.c" "$src/timer.c" "$src/log.c" "$src/map.c"
	"$src/jobwire.c" "$src/spawn.c" "$src/environment.c" "$src/console.c")

"$cc" "${flags[@]}" "${sanitizers[@]}" -include "$here/include/darwin.h" \
	-c -o "$dir/posix-asan.o" "$src/posix.c"
"$cc" "${flags[@]}" "${sanitizers[@]}" -o "$dir/check-asan" "${files[@]}" "$dir/posix-asan.o"
"$cc" "${flags[@]}" -O2 -include "$here/include/darwin.h" -c -o "$dir/posix-opt.o" "$src/posix.c"
"$cc" "${flags[@]}" -O2 -o "$dir/check-opt" "${files[@]}" "$dir/posix-opt.o"

ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/check-asan"
"$dir/check-opt"
echo "launchd_exits: both builds passed"
