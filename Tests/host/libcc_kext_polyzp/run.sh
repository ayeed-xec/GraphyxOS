#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# cckem: Apple's KEM interface over our ML-KEM. Both parameter sets
# (Kyber768/Kyber1024 on the wire) key-generate from a fixed seed pair,
# encapsulate deterministically, agree on the shared secret, and reject
# tampered ciphertexts with the implicit rejection rather than an error.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_polyzp.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The library is one archive: the wrapper drives ccmlkem's keygen,
# encapsulate and decapsulate units.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_polyzp/check.c"
"$dir/check"
