#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds AppKit's colour arithmetic with sanitizers and checks it against the published
# formulas. Builds into BUILD_DIR, or a new temporary folder, and deletes nothing.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/Frameworks/AppKit/src/core"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
    -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)

clang "${warn[@]}" "${san[@]}" -I "$src" "$here/check.c" "$src/color.c" -lm -o "$out/check"
"$out/check"
