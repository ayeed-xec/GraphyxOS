#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The enabled and disabled state of launchd: overrides.c, state_file.c on a disk in
# memory that loses its power, and launchd_state as a process on real files. Built into a
# fresh directory under .scratch/launchd_state/, once with AddressSanitizer and
# UndefinedBehaviorSanitizer and once optimised without them. LIBFUZZER_SECONDS=n also
# runs libFuzzer on the property list for so long (clang only).
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_state"
	dir=$(mktemp -d "$root/.scratch/launchd_state/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
set_files=("$src/overrides.c" "$src/map.c" "$src/hash.c" "$src/plist.c" "$src/log.c" "$src/target.c"
	"$here/overrides_check.c")
files=("${set_files[@]}" "$src/state_file.c" "$here/main.c" "$here/disk.c" "$here/file_check.c"
	"$here/program_check.c")
warnings=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -I"$src" -I"$here")
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1

# Each launchd_state has a directory of its own, and files of whoever runs the suite.
check()
{
	local name=$1
	shift
	mkdir "$dir/$name"
	"$cc" "${warnings[@]}" "$@" -DSTATE_FILE_OWNER="$(id -u)" -DSTATE_PARENT="\"$dir/$name\"" \
		-o "$dir/launchd_state-$name" "$src/launchd_state.c" "$src/state_file.c"
	"$cc" "${warnings[@]}" "$@" -o "$dir/check-$name" "${files[@]}"
	"$dir/check-$name" "$dir/launchd_state-$name" "$dir/$name"
}

check asan "${sanitizers[@]}"
check opt -O2
if [ -n "${LIBFUZZER_SECONDS:-}" ]; then
	"$cc" "${warnings[@]}" "${sanitizers[@]}" -fsanitize=fuzzer -o "$dir/fuzz" \
		"${set_files[@]}" "$here/fuzz.c"
	(cd "$dir" && ./fuzz -max_total_time="$LIBFUZZER_SECONDS" -max_len=4096)
fi
echo "launchd_state: both builds passed"
