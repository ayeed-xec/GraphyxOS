#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# g_crypto_funcs milestone M8, second half: the table this library hands to
# register_crypto_functions(). Compiled against XNU's own register_crypto.h
# (with this library's headers in front of the vendored corecrypto ones), so
# the header flip is checked by the same build that checks every field.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_registry.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
xnu="$root/Kernel/xnu"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# Our include directory first: that is the order the kernel build uses, and it
# is what makes <corecrypto/ccmode.h> resolve to this library's aggregate.
#
# The vendored headers are searched after the SDK, not before it: XNU's
# Availability.h predates visionos() and driverkit(), so its four-argument
# __API_AVAILABLE rejects the six-argument calls the macOS SDK makes. XNU-only
# headers such as register_crypto.h still resolve through -idirafter.
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-idirafter "$xnu/EXTERNAL_HEADERS" \
	-idirafter "$xnu/libkern" \
	-o "$dir/check" \
	"${units[@]}" \
	"$root/Tests/host/libcc_kext_registry/check.c" \
	"$root/Tests/host/libcc_kext_registry/flip.c"
"$dir/check"
