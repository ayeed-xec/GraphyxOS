#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ML-KEM (FIPS 203) in Kernel/libcc_kext: the three parameter sets against
# vectors produced by an independent implementation (PQClean's Ml-Kem, through
# the kyber-py bindings), the shared-secret and key digests those vectors pin,
# the implicit-rejection path, and the encodings' sizes.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_mlkem.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The module itself, the SHA-3/SHAKE it is built on, cc_clear, and the CPU
# probe the digest backends dispatch through.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/pqc" "$library/src/digest" -name "*.c" | sort)
units+=("$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
# src/pqc also holds xwing.c, which calls ccx25519_base; the whole directory is
# compiled, so the curve it needs comes along.
units+=("$library/src/ecc/curve25519.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_mlkem/check.c"
"$dir/check"
