#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What Security's key files call in Kernel/libcc_kext, without another library:
# see test.toml. With ASan and UBSan, and with the portable backends too.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_keys.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

clang -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-I"$library/include" -o "$dir/check" "${units[@]}" \
	"$root/Tests/host/libcc_kext_keys/check.c"
CC_NO_ACCEL=1 "$dir/check"
"$dir/check"
