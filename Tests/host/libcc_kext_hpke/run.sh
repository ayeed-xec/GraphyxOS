#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# HPKE (RFC 9180) in Kernel/libcc_kext: DHKEM(X25519, HKDF-SHA256),
# HKDF-SHA256 and AES-128-GCM, base and PSK mode, against the RFC's own
# Appendix A.1.1 and A.1.2 values at every stage of the key schedule, plus the
# refusal paths (bad tag, bad encapsulation, wrong mode, NULL arguments).
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_hpke.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The whole library: the suite needs X25519, HKDF, HMAC-SHA256, AES-128-GCM and
# the CPU dispatch all three of them share, and the library is one archive.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_hpke/check.c"
"$dir/check"
