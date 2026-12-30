#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The X25519 key exchange of Kernel/libcc_kext against RFC 7748 section 6.1.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_dh.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# X25519 and cc_clear: the tree also carries unrelated families
# (der, kdf, ...) whose build state is not this test's subject.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/ecc" "$library/src/digest" -name "*.c" | sort)
units+=("$library/src/mac/hmac.c" "$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_dh/check.c"
"$dir/check"
