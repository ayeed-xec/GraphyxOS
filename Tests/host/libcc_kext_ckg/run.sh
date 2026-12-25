#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Collaborative key generation (ccckg) in Kernel/libcc_kext: the commitment
# formula against an independently computed SHA-256, the contributor and the
# owner agreeing on P and on sk by two different routes (point addition versus
# scalar addition), and the refusal paths (a tampered opening, a zero scalar, a
# share off the curve).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ckg.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_ckg/check.c"
"$dir/check"
