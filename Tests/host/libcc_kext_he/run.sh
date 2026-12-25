#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# cche (BFV homomorphic encryption, Kernel/libcc_kext): the round trip, the
# homomorphic add and multiply against plaintext arithmetic mod t, a depth-2
# chain, and the parameter refusals. Host-only, like the other module suites.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_he.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_he/check.c"
"$dir/check"
