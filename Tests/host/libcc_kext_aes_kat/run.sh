#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# AES known-answer tests: FIPS 197 Appendix C and NIST SP 800-38A F.1.1, each
# vector in both directions. Host-only, compiled from the library sources the
# kernel will include, through the public <corecrypto/ccaes.h> interface.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_aes_kat.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, wherever the family directories put it.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_aes_kat/check.c"
"$dir/check"
