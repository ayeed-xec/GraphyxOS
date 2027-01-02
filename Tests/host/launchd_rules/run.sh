#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# launchd's rules that need no kernel: targets, who may do what, session types
# and the variables of a domain. Built twice into a fresh directory under
# .scratch/launchd_rules/, once with AddressSanitizer and
# UndefinedBehaviorSanitizer and once optimised without them.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_rules"
	dir=$(mktemp -d "$root/.scratch/launchd_rules/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
flags=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -I"$src" -I"$here")
files=("$src/target.c" "$src/access.c" "$src/environment.c" "$src/plist.c" "$src/hash.c" "$src/log.c"
	"$here/check.c" "$here/target_check.c" "$here/access_check.c" "$here/session_check.c"
	"$here/environment_check.c" "$here/fuzz.c")

# Commands/launchctl compiles target.c too, without the rest of launchd.
"$cc" "${flags[@]}" -O2 -o "$dir/target-alone" "$src/target.c" "$here/target_alone.c"
"$dir/target-alone"

"$cc" "${flags[@]}" -O1 -g -fno-inline \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer -o "$dir/check-asan" "${files[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/check-asan"

"$cc" "${flags[@]}" -O2 -o "$dir/check-opt" "${files[@]}"
"$dir/check-opt"
echo "launchd_rules: both builds passed"
