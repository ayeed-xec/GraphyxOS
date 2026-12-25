#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ccvrf: ECVRF-EDWARDS25519-SHA512-TAI of RFC 9381. The proof, public key
# and output are checked against the standard's Appendix B.3 vectors
# (Examples 16-18), then: proof round-trip with matching outputs,
# determinism, the hash of a proof standing alone, refusal of tampered
# proofs, tampered messages, wrong keys and malformed arguments, and the
# suite's group order against the library's scalar arithmetic.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_vrf.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The library is one archive: the VRF wrapper drives the shared ed25519
# field and point units.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_vrf/check.c"
"$dir/check"
