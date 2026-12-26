#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# MemorySanitizer taint lane for the libcc_kext DES, RSA and SRP secrets.
# The instrumented build needs clang with its MSan runtime; where that cannot
# link, the script prints a skip line and exits 77, which counts as a skip, and
# LIBCC_REQUIRE_TOOLCHAIN=1 turns the skip into a failure.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-"$root/.scratch/libcc_kext_msan/run.$$"}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

msan_cc=${MSAN_CC:-}
if [ -z "$msan_cc" ]; then
	for candidate in clang clang-18; do
		command -v "$candidate" >/dev/null 2>&1 || continue
		if printf 'int main(void) { return 0; }\n' |
			"$candidate" -x c -fsanitize=memory -o "$dir/msanprobe" - >/dev/null 2>&1; then
			msan_cc=$candidate
			break
		fi
	done
fi
if [ -z "$msan_cc" ]; then
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "libcc_kext_msan: clang with a MemorySanitizer runtime is required here" >&2
		exit 1
	fi
	echo "libcc_kext_msan: SKIP: no compiler with a MemorySanitizer runtime"
	exit 77
fi

"$msan_cc" -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=memory -fno-omit-frame-pointer -fno-sanitize-memory-param-retval \
	-I"$library/include" \
	-o "$dir/check" "${units[@]}" "$root/Tests/host/libcc_kext_msan/check.c"

# Hardware-crypto instructions do not carry MemorySanitizer shadow, so this
# lane runs the portable C paths (CC_NO_ACCEL) where the taint is tracked.
CC_NO_ACCEL=1 MSAN_OPTIONS=halt_on_error=1:exit_code=86 \
	"$dir/check"
