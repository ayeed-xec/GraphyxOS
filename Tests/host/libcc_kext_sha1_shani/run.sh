#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# SHA-1 on the SHA extensions (Kernel/libcc_kext/src/digest/sha1_shani.c):
# FIPS 180-4 digests through the public interface, the compression function
# against an independent 80-round reference over 300 blocks, multi-block and
# zero-block calls, and every streaming split of a 130-byte message.
# Host-only: it compiles the library for this machine.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_sha1_shani.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
if [ "$(uname -m)" != x86_64 ]; then
	echo "libcc_kext_sha1_shani: SKIP: the SHA extension unit is x86_64 only"
	exit 0
fi
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/digest" -name '*.c' | sort)
units+=("$library/src/mac/hmac.c" "$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_sha1_shani/check.c"
"$dir/check"
