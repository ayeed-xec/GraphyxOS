#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ccxof: the FIPS 202 XOF state machine over the kernel's Keccak sponge. The
# checks pin SHAKE128/256 example outputs through the one-shot calls,
# streaming absorption in awkward chunks, output continuation across
# squeezes, the refuse-after-squeeze phase boundary, and zeroing on clear.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_xof.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The library is one archive: the XOF drives the Keccak permutation and the
# SHAKE one-shots in the digest units, and needs cc_clear like every suite.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_xof/check.c"
"$dir/check"
