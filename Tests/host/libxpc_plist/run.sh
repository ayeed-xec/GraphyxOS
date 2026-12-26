#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# xpc_create_from_plist() of Libraries/libxpc: thousands of property lists
# against Python's plistlib, then mutated ones, under AddressSanitizer and
# UndefinedBehaviorSanitizer. FUZZ_SECONDS (10) and FUZZ_SEED (1) set the second
# part. BLOCKS_CC is as for libxpc_behaviour, whose Mach headers this borrows.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libxpc_plist.XXXXXX")}
cc=${BLOCKS_CC:-clang}
model=$root/Tests/host/libxpc_behaviour
library=$root/Libraries/libxpc
mkdir -p "$dir"

if [ "$(uname -s)" != Linux ]; then
	echo "libxpc_plist: SKIP: the Mach model builds on Linux only"
	exit 0
fi

# Objects reach into connections and pipes, which no property list makes.
"$cc" -std=gnu11 -O1 -g -fblocks -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-I"$model/include" -I"$library/src" -I"$library/include" -o "$dir/check" \
	"$library/src/plist.c" "$library/src/object.c" "$library/src/primitives.c" \
	"$library/src/container.c" "$here/unused.c" "$here/check.c" -lpthread
python3 "$here/cases.py" --corpus >"$dir/corpus"
"$dir/check" fuzz "${FUZZ_SECONDS:-10}" "${FUZZ_SEED:-1}" <"$dir/corpus" &
fuzz=$!
status=0
python3 "$here/cases.py" "$dir/check" || status=1
wait "$fuzz" || status=1
exit "$status"
