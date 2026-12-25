#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_pqc_diff.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/diff" \
	"${units[@]}" "$root/Tests/host/libcc_kext_pqc_diff/diff.c"

"$dir/diff" >"$dir/out.bin"
echo "libcc_kext_pqc_diff: the lattice arithmetic, key exchanges and signatures agree ($(wc -c <"$dir/out.bin" | tr -d ' ') bytes, checksum $(cksum <"$dir/out.bin" | cut -d' ' -f1))"
