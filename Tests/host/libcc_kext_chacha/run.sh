#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ChaCha20, Poly1305 and the ChaCha20-Poly1305 AEAD (Kernel/libcc_kext) against
# the RFC 8439 vectors, including SHA-1 and the 255*HashLen output limit, plus
# the batched calls: any stream longer than one vector pass must match one
# scalar block per counter, over a non-zero input. Every case runs in both
# acceleration modes, and on an arm64 macOS host again as x86_64 under Rosetta,
# because that is the machine's only way to execute the SSE/AVX passes.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_chacha.XXXXXX")}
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
		"${units[@]}" "$root/Tests/host/libcc_kext_chacha/check.c"
	printf '  %-6s CC_NO_ACCEL=%s\n' "${arch:-host}" "$accel"
	CC_NO_ACCEL="$accel" $runner "$out"
}

leg "" 0 ""
leg "" 1 ""

if [ "$(uname -m)" = arm64 ] && arch -x86_64 /usr/bin/true 2>/dev/null; then
	leg x86_64 0 "arch -x86_64"
	leg x86_64 1 "arch -x86_64"
fi
