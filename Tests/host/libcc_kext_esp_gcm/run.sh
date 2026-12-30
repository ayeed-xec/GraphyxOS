#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# IPsec's AES-GCM and AES-GMAC through xnu's own corecrypto_aes.c, in the order
# bsd/netinet6/esp_rijndael.c calls it, over this library's table.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
suite="$root/Tests/host/libcc_kext_esp_gcm"
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_esp_gcm.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
xnu="$root/Kernel/xnu"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# This library's headers first and xnu's last, as in libcc_kext_registry.
paths=(-I"$library/include" -I"$suite/shim"
	-idirafter "$xnu/EXTERNAL_HEADERS" -idirafter "$xnu/libkern")

# xnu's file is published code and is held to errors only.
clang -std=gnu11 -O2 -w "${paths[@]}" -c -o "$dir/corecrypto_aes.o" \
	"$xnu/libkern/crypto/corecrypto_aes.c"
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow "${paths[@]}" \
	-o "$dir/check" "${units[@]}" "$suite/check.c" "$dir/corecrypto_aes.o"
"$dir/check"
CC_NO_ACCEL=1 "$dir/check"
