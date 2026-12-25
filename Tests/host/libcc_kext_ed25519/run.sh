#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Ed25519 (Kernel/libcc_kext) against the RFC 8032 section 7.1 vectors,
# signature and message corruption, non-canonical S and invalid public keys.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ed25519.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The units under test, plus the digest and constant-time helpers they call.
units=(
	"$library/src/ecc/ed25519.c"
	"$library/src/ecc/ed25519_field.c"
)
support=()
while IFS= read -r line; do support+=("$line"); done < <(find "$library/src/digest" "$library/src/misc" -name '*.c' | sort)
support+=("$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do support+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "${support[@]}" "$root/Tests/host/libcc_kext_ed25519/check.c"
"$dir/check"
