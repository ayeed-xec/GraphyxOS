#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# dudect-style timing measurements for the libcc_kext primitives that
# Docs/design/LIBCC_KEXT-CONSTANT-TIME.md flags as variable-time: AES and DES
# block functions, CMAC, CBC-CS3, ccrng_uniform and the DER decoder.
# Host-only: it compiles the library for this machine and times it here, so
# the numbers say something about this host's build, not about every target.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ct.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-O2 \
	-o "$dir/ct" \
	"${units[@]}" "$root/Tests/host/libcc_kext_ct/ct.c" -lm
"$dir/ct"
