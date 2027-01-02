#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Fuzzes the reader of the service's settings. FUZZ_SECONDS is how long (10 without it), and
# FUZZ_CORPUS a folder that keeps what it finds.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/coreaudiod_settings_fuzz.XXXXXX")}
corpus=${FUZZ_CORPUS:-$dir/corpus}
mkdir -p "$dir" "$corpus" "$dir/seeds"
printf 'coreaudiod 1\noutput card 0\ninput b\nsystem c\nmono 1\ndevice 48000 1 500000 0 card 0\ndevice 44100 0 1000000 1 b\n' \
	>"$dir/seeds/all"

. "$root/Tests/host/audiofile_fuzz/fuzzer.sh"
clang -std=gnu2x -O1 -g -Wall -Wextra -Werror -Wshadow -I"$root/Services/coreaudiod/src/core" \
	"${fuzzer[@]}" \
	"$root/Services/coreaudiod/src/core/settings.c" \
	"$root/Tests/host/coreaudiod_settings_fuzz/fuzz.c" -lm -o "$dir/fuzz"
"$dir/fuzz" -max_total_time="${FUZZ_SECONDS:-10}" -max_len=4096 -timeout=10 \
	-print_final_stats=1 -artifact_prefix="$dir/" "$corpus" "$dir/seeds" >"$dir/log.txt" 2>&1 || {
	grep -v REDUCE "$dir/log.txt" | tail -n 40
	exit 1
}
grep 'stat::number_of_executed_units' "$dir/log.txt"
echo "coreaudiod_settings_fuzz: nothing found"
