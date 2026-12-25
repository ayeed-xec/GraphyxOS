#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# X-Wing (draft-connolly-cfrg-xwing-kem-11) in Kernel/libcc_kext: the three
# test vectors of the draft's Appendix C (key, ciphertext and shared-secret
# digests, byte-exact), decapsulation of the draft's ciphertext, the
# encapsulation-key check of FIPS 203 section 7.2, the implicit-rejection path
# and the argument checks the header promises.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_xwing.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The hybrid KEM, the ML-KEM it is built on, the SHA-3/SHAKE and SHA-2 both
# use, the X25519 it combines with, cc_clear, and the CPU probe the digest
# backends dispatch through.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/pqc" "$library/src/digest" -name "*.c" | sort)
units+=("$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
units+=("$library/src/ecc/curve25519.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_xwing/check.c"
"$dir/check"
