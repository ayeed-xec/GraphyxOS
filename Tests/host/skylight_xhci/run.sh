#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for ws_xhci_ring.c: the WS-23 xHCI ring layout and cycle rules of
# the public specification revision 1.1, chapter 6, with address and undefined
# sanitizers, clang and gcc-14 -Werror.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
inc=(-I "$root/Kernel/Extensions/IOUSBXHCI/src" -I "$root/PrivateFrameworks/SkyLight/src/shared")
src="$root/Kernel/Extensions/IOUSBXHCI/src/ws_xhci_ring.c"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check" "$here/check.c" "$src"
"$out/check"

if command -v gcc-14 >/dev/null 2>&1; then
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "$here/check.c" "$src"
    "$out/check-gcc"
else
    echo "skylight_xhci: PARTIAL SKIP gcc-14: not installed"
fi
