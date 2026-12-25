#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Signed key exchange (ccsigma) in Kernel/libcc_kext: both sides agreeing on
# the transcript and on their tags, traffic sealed in both directions over
# several sequence numbers, and the refusal paths (an altered tag, an altered
# ciphertext, a wrong authentication key, a reflected share, a share off the
# curve). The ChaCha20-Poly1305 it seals with has its own suite.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_sigma.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name "*.c" | sort)
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_sigma/check.c"
"$dir/check"
