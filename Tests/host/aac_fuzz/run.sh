#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libFuzzer over the decoder of AAC, under the address and undefined behaviour
# sanitizers. FUZZ_SECONDS sets the time (default 10), FUZZ_CORPUS a directory that keeps what
# was found.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/aac_fuzz.XXXXXX")}
corpus=${FUZZ_CORPUS:-$dir/corpus}
mkdir -p "$dir" "$corpus" "$dir/seeds"

here=$root/Tests/host/aac_fuzz
build=(clang -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow
	-I"$root/Libraries/libaudiocore/include" -I"$root/Libraries/libaac/include" -I"$root/Libraries/libaac/src"
	"$root"/Libraries/libaac/src/*.c "$here/fuzz.c" -lm)
"${build[@]}" -DSEEDS -o "$dir/seed"
"$dir/seed" "$dir/seeds"
"${build[@]}" -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -o "$dir/fuzz"
if [ -n "${FUZZ_OUT:-}" ]; then
	mv "$dir/fuzz" "$FUZZ_OUT/aac"
	mv "$dir/seeds" "$FUZZ_OUT/aac.seeds"
	echo "-max_len=8192 -timeout=10" >"$FUZZ_OUT/aac.flags"
	exit 0
fi
"$dir/fuzz" -max_total_time="${FUZZ_SECONDS:-10}" -max_len=8192 -timeout=10 \
	-print_final_stats=1 -artifact_prefix="$dir/" "$corpus" "$dir/seeds" >"$dir/log.txt" 2>&1 || {
	grep -v REDUCE "$dir/log.txt" | tail -n 40
	exit 1
}
grep 'stat::number_of_executed_units' "$dir/log.txt"
echo "aac_fuzz: nothing found"
