#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# On the host: the hash IOGraphicsFamily names a display's EDID with, and what
# drivers say about modes. clang and gcc-14, address and undefined sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
support="$(cd "$here/../../.." && pwd)/Kernel/Extensions/IOGraphicsFamily-support"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

for compiler in clang gcc-14; do
	if ! command -v "$compiler" >/dev/null 2>&1; then
		echo "iographics_support: $compiler not installed; skipped"
		continue
	fi
	"$compiler" -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$support/include" -o "$out/check-$compiler" \
		"$here/check.c" "$support/src/xxh64.c"
	"$out/check-$compiler"
done
