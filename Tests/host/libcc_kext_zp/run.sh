#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# cczp and ccprime in Kernel/libcc_kext: the field laws of the RFC 5054
# 1024-bit group, the RFC 3526 2048-bit group and the P-256 prime against
# python3-computed values, the Fermat inverse, cczp_pow against pow(), the 2^32
# limb boundary, the rejection rules, and Miller-Rabin classifications of
# published primes and composites. Host-only: it compiles the library for this
# machine with the headers the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_zp.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The field/prime units and the pieces ccprime_random needs from the DRBG.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/digest" -name '*.c' | sort)
units+=(
	"$library/src/ccn/ccn.c"
	"$library/src/ccn/ccn_div.c"
	"$library/src/ccn/ccn_mul.c"
	"$library/src/ccn/zp.c"
	"$library/src/ccn/prime.c"
	"$library/src/rand/rng.c"
	"$library/src/rand/kprng.c"
	"$library/src/rand/drbg_hmac.c"
	"$library/src/rand/ctr_drbg.c"
	"$library/src/modes/aes_core.c"
	"$library/src/modes/aes_dispatch.c"
	"$library/src/modes/aes_ni.c"
	"$library/src/mac/hmac.c"
	"$library/src/misc/cc_misc.c"
	"$library/src/cpu/probe.c"
)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_zp/check.c"
"$dir/check"
