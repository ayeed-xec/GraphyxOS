#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_chapoly_diff.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -O2 -pthread -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/diff" \
	"${units[@]}" "$root/Tests/host/libcc_kext_chapoly_diff/diff.c"

CC_NO_ACCEL=1 "$dir/diff" >"$dir/oracle.bin"
"$dir/diff" >"$dir/accel.bin"
cmp "$dir/oracle.bin" "$dir/accel.bin"
for feature in neon avx2 ssse3 avx512f avx512ifma v; do
	CC_CPU_DISABLE=$feature "$dir/diff" >"$dir/no-$feature.bin"
	cmp "$dir/oracle.bin" "$dir/no-$feature.bin"
done
echo "libcc_kext_chapoly_diff: accelerated output equals the portable oracle ($(wc -c <"$dir/oracle.bin" | tr -d ' ') bytes)"
