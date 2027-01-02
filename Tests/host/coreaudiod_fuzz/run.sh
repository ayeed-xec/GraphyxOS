#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libFuzzer over the messages that programs send to the service, under the address and undefined
# behaviour sanitizers. FUZZ_SECONDS sets the time (default 10), FUZZ_CORPUS a directory that keeps what
# was found.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/coreaudiod_fuzz.XXXXXX")}
corpus=${FUZZ_CORPUS:-$dir/corpus}
mkdir -p "$dir" "$corpus" "$dir/seeds"

. "$root/Tests/host/coreaudiod_hub/suite.sh"
build=(clang -std=gnu2x -O1 -g -Wall -Wextra -Werror -Wshadow "${sound_flags[@]}"
	-I"$root/Libraries/libaudiocore/include" "$root/Libraries/libaudiocore/src/message.c"
	"$root/Services/coreaudiod/src/core/hub.c" "$root/Tests/host/coreaudiod_fuzz/fuzz.c" -lm)
"${build[@]}" -DSEEDS -o "$dir/seed"
"$dir/seed" "$dir/seeds"
"${build[@]}" -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -o "$dir/fuzz"
"$dir/fuzz" -max_total_time="${FUZZ_SECONDS:-10}" -max_len=4096 -timeout=10 \
	-print_final_stats=1 -artifact_prefix="$dir/" "$corpus" "$dir/seeds" >"$dir/log.txt" 2>&1 || {
	grep -v REDUCE "$dir/log.txt" | tail -n 40
	exit 1
}
grep 'stat::number_of_executed_units' "$dir/log.txt"
echo "coreaudiod_fuzz: nothing found"
