#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The parts of fseventsd that need no kernel: the kernel's records and the messages of
# clients, each with a fuzzer, the numbers of events, the table of
# watched paths, and the streams against clients that behave at random.
# Built with AddressSanitizer and UndefinedBehaviorSanitizer, and optimised without
# them. FUZZ_SECONDS (3) and FUZZ_SEED (1) set the fuzzers. fuzz.sh is the same parsers
# under libFuzzer, whose runtime our own compiler does not have.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
mkdir -p "$root/.scratch/fseventsd"
dir=$(mktemp -d "$root/.scratch/fseventsd/run.XXXXXX")
cc=${CC:-clang}

src="$root/Services/fseventsd/src"
launchd="$root/Services/launchd/src"
flags=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -I"$src" -I"$launchd")
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
files=("$src/device.c" "$src/ids.c" "$src/saved_form.c" "$src/routes.c" "$src/changes.c" "$src/wire.c" "$src/streams.c"
	"$launchd/map.c" "$launchd/hash.c" "$here/main.c")

"$cc" "${flags[@]}" "${sanitizers[@]}" -o "$dir/check-asan" "${files[@]}"
"$cc" "${flags[@]}" -O2 -o "$dir/check-opt" "${files[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
	"$dir/check-asan" "$((${FUZZ_SECONDS:-3} * 1000))" "${FUZZ_SEED:-1}"
"$dir/check-opt" 500 "${FUZZ_SEED:-1}"
echo "fseventsd: both builds passed"
