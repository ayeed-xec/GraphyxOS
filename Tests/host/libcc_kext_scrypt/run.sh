#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# RIPEMD-160 (Kernel/libcc_kext) against the 1996 specification's own example
# set and the million-'a' case, plus streaming calls split across the 64-byte
# block boundary.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_scrypt.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The KDF units, their digests and HMAC, cc_clear, and libc for malloc: the tree also carries unrelated families
# (der, kdf, ...) whose build state is not this test's subject.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/kdf" "$library/src/digest" "$library/src/mac" "$library/src/modes" -name "*.c" | sort)
units+=("$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_modes_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_scrypt/check.c"
"$dir/check"
