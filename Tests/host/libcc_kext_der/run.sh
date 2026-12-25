#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# DER (X.690) encoding and decoding in Kernel/libcc_kext: a generated RSA-2048
# SubjectPublicKeyInfo re-encoded byte for byte, every proper truncation
# rejected, INTEGER/OCTET STRING/BIT STRING/SEQUENCE/OID/NULL round trips and
# the malformed header, length and content forms. Host-only: it compiles the
# library for this machine with the headers the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_der.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# One translation unit per file, wherever the family directories put it.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_der/check.c"
"$dir/check"
