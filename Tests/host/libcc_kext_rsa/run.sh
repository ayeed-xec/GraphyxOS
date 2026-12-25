#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# RSA PKCS#1 v1.5 signature verification in Kernel/libcc_kext: a generated
# RSA-2048 key's SHA-256 and SHA-1 signatures verify, and a flipped byte, s >= n,
# wrong and truncated lengths, a short 0x01 pad and a wrong digest are all
# rejected. Host-only: it compiles the library for this machine with the
# headers the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_rsa.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, wherever the family directories put it.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_rsa/check.c"
"$dir/check"
