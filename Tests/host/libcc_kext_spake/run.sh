#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# SPAKE2+ (RFC 9383) in Kernel/libcc_kext: Appendix C's P-256/SHA-256 vector
# end to end (L, shareP, shareV, Z, V, K_main, the confirmation keys, K_shared
# and the two confirmation tags), a handshake the RFC does not fix, and the
# refusal paths (an off-curve share, an off-curve registration point, a
# transcript field over its cap, a NULL context, a tag that differs in one
# bit). Host-only: it compiles the library for this machine with the headers
# the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_spake.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The library is one archive: SPAKE2+ needs P-256's point arithmetic, SHA-256,
# HKDF, HMAC and the same units every other suite links.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_spake/check.c"
"$dir/check"
