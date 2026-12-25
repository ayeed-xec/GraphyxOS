#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# NIST P-384 and P-521 in Kernel/libcc_kext: the RFC 6979 A.2.6 and A.2.7
# deterministic signatures, the RFC 5903 8.2 and 8.3 ECDH agreements, key
# derivation from a private key, and the rejections ccp384.h promises. Host
# only: it compiles the library for this machine.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_p384.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/ecc" "$library/src/digest" -name '*.c' | sort)
units+=("$library/src/mac/hmac.c" "$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_p384/check.c"
"$dir/check"
