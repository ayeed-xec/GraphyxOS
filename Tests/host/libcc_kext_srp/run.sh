#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# SRP-6a (RFC 5054) in Kernel/libcc_kext: the 1024-bit group's Appendix B
# vector end to end (k, x, v, A, B, u, the premaster secret and the session
# key), a fresh handshake the RFC does not fix, and the refusal paths (a value
# at or above N, a zero public value, NULL arguments, groups the arithmetic
# cannot take). Host-only: it compiles the library for this machine with the
# headers the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_srp.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
# The library is one archive: SRP needs the digest it hashes with, cc_clear,
# and the same units every other suite links.
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_srp/check.c"
"$dir/check"
