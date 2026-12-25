#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# SHA3-224/256/384/512 and SHAKE128/256 (Kernel/libcc_kext) against FIPS 202:
# the empty message, "abc" and the million-'a' case for each digest, streaming
# calls, and SHAKE128/256 one-shot and split squeeze/absorb.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_sha3.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# Only the digest units, HMAC and cc_clear: the tree also carries unrelated
# families (der, kdf, ...) whose build state is not this test's subject.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/digest" -name '*.c' | sort)
units+=("$library/src/mac/hmac.c" "$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_sha3/check.c"
"$dir/check"
