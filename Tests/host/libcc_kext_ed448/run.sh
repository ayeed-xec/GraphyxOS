#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# X448 (RFC 7748) and Ed448 (RFC 8032 section 7.4) in Kernel/libcc_kext: the
# published vectors, an X448 Diffie-Hellman round trip, and the rejections the
# headers promise. Host-only: it compiles the library for this machine.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ed448.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/ecc" "$library/src/digest" -name '*.c' | sort)
units+=("$library/src/mac/hmac.c" "$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_ed448/check.c"
"$dir/check"
