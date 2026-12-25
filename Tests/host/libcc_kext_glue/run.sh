#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The platform surface Apple's libcc_kext supplied: the CPU probes, the
# injected allocator and console, the hardware random source. Host-only,
# compiled from the library sources the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_glue.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_glue/check.c"

"$dir/check"
