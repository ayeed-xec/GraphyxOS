#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# AES-GCM (Kernel/libcc_kext) against the NIST SP 800-38D example vectors,
# including a non-96-bit IV and tag rejection. Host-only: it compiles the
# library for this machine with the headers the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_gcm.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, wherever the family directories put it.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_gcm/check.c"
"$dir/check"
