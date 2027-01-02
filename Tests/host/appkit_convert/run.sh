#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the code between the window server's terms and AppKit's with sanitizers and checks
# places, rounding, limits, event types and phases. Builds into BUILD_DIR, or a new temporary
# folder, and deletes nothing.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/Frameworks/AppKit/src/server"
shared="$root/PrivateFrameworks/SkyLight/src/shared"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
    -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)

clang "${warn[@]}" "${san[@]}" -I "$src" -I "$shared" "$here/check.c" "$src/convert.c" -lm \
    -o "$out/check"
"$out/check"
