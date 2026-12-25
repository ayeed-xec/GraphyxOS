#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# AES-CTR (Kernel/libcc_kext) against a per-block oracle: a call longer than one
# batch must produce the same keystream as one AES block per counter, and a
# partial tail or a split call must continue that stream rather than restart it.
# Every case runs in both acceleration modes, so CC_NO_ACCEL=1 has to reach
# every accelerated counter path. On an arm64 macOS host the same cases run
# again as x86_64 under Rosetta, because that is the only way this machine can
# execute the SSE/AVX counter loops at all.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ctr.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, wherever the family directories put it.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

leg() {
	local arch=$1 accel=$2 runner=$3
	local out="$dir/check-${arch:-host}-${accel}"
	local target=()

	if [ -n "$arch" ]; then
		target=(-arch "$arch")
	fi
	clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
		${target[@]+"${target[@]}"} \
		-I"$library/include" \
		-o "$out" \
		"${units[@]}" "$root/Tests/host/libcc_kext_ctr/check.c"
	printf '  %-6s CC_NO_ACCEL=%s\n' "${arch:-host}" "$accel"
	CC_NO_ACCEL="$accel" $runner "$out"
}

leg "" 0 ""
leg "" 1 ""

if [ "$(uname -m)" = arm64 ] && arch -x86_64 /usr/bin/true 2>/dev/null; then
	leg x86_64 0 "arch -x86_64"
	leg x86_64 1 "arch -x86_64"
fi
