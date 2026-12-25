#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The M8 g_crypto_funcs digest/HMAC/random dispatch (Kernel/libcc_kext)
# against the FIPS and RFC 4231/2202 vectors, an independently computed
# HMAC_DRBG/SHA-256 stream, and every unknown-algorithm rejection path.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_dispatch.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, wherever the family directories put it.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_dispatch/check.c"
clang -std=gnu11 -Wall -Wextra -Werror -DKERNEL -I"$library/src/cpu" \
	-o "$dir/kernel" "$library/src/cpu/probe.c" "$root/Tests/host/libcc_kext_dispatch/kernel/check.c"
"$dir/kernel"
"$dir/check"
