#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# StartCalendarInterval and time zones, against a slow model, the C library and
# damaged files. Built twice into a fresh directory under
# .scratch/launchd_calendar/, once with AddressSanitizer and
# UndefinedBehaviorSanitizer and once optimised without them, which also looks
# at more years. The last lines say what the worst cases cost.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_calendar"
	dir=$(mktemp -d "$root/.scratch/launchd_calendar/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}

src="$root/Services/launchd/src"
flags=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -I"$src" -I"$here")
files=("$src/calendar.c" "$src/plist.c" "$src/hash.c" "$src/log.c"
	"$here/check.c" "$here/files.c" "$here/parse_check.c" "$here/zone_check.c"
	"$here/next_check.c" "$here/model.c" "$here/fuzz.c" "$here/cost.c")

"$cc" "${flags[@]}" -O1 -g \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer -o "$dir/check-asan" "${files[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/check-asan"

"$cc" "${flags[@]}" -O2 -DCALENDAR_THOROUGH -o "$dir/check-opt" "${files[@]}"
"$dir/check-opt"
"$dir/check-opt" cost
echo "launchd_calendar: both builds passed"
