#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What GOPFramebuffer takes from the loader's node, on the host (ADR-613): no node
# leads outside of the device's memory. clang and gcc-14 with -Werror, address and
# undefined sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
extensions="$(cd "$here/../../.." && pwd)/Kernel/Extensions"
core="$extensions/GOPFramebuffer/src"
out="${BUILD_DIR:-$(mktemp -d)}"
# The name Kernel/families.sh installs the header under.
mkdir -p "$out/include/IOKit/graphics"
cp "$extensions/IOGraphicsFamily-support/include/IOFramebufferModes.h" "$out/include/IOKit/graphics/"

for compiler in clang gcc-14; do
	if ! command -v "$compiler" >/dev/null 2>&1; then
		echo "gop_framebuffer: $compiler not installed; skipped"
		continue
	fi
	"$compiler" -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$core" -I "$out/include" -o "$out/check-$compiler" \
		"$here/check.c" "$core/gop_framebuffer.c"
	"$out/check-$compiler"
done
