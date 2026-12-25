#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The kernel PRNG provider of Kernel/libcc_kext (cckeckext_kprng_funcs) against
# a model built from the CTR_DRBG it runs on, its refusals, and concurrent use.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_kprng.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, for the families this test links against.
# (src/der is not part of the random interface and is left out.)
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/cpu" "$library/src/digest" "$library/src/mac" "$library/src/misc" \
	"$library/src/modes" "$library/src/rand" -name '*.c' | sort)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_modes_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_kprng/check.c" -lpthread
"$dir/check"
