#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds mkmanifest for the host into $BUILD_DIR (default build/boot): the
# tool, the loader's verifier and policy rules, and the Ed25519 and SHA-2
# units of Kernel/libcc_kext. No source is copied.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="${BUILD_DIR:-$root/build/boot}"
mkdir -p "$out"

library="$root/Kernel/libcc_kext"
units=("$library/src/ecc/ed25519.c" "$library/src/ecc/ed25519_field.c" "$library/src/cpu/probe.c")
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/digest" "$library/src/misc" -name '*.c' | sort)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")

clang -std=gnu11 -O2 -Wall -Wextra -Werror -I "$root/Boot/loader" -I "$root/Boot/include" -I "$library/include" \
	-o "$out/mkmanifest" "$here/mkmanifest.c" "$root/Boot/loader/manifest.c" \
	"$root/Boot/loader/policy.c" "${units[@]}"
echo "$out/mkmanifest"
