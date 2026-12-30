#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The window server on the host: connects, HELLO and the token claims (ADR-401 to ADR-404),
# displays, windows, commits, surfaces, the cursor, input routing, disconnects, restore,
# back pressure, garbage, allocation failures in turn and a two-window picture, with
# address and undefined sanitizers and clang plus gcc-14 where installed.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/PrivateFrameworks/SkyLight/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$src" -I "$src/server" -I "$src/shared")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

core=("$src/server/ws_server.c" "$src/server/ws_scene.c" "$src/server/ws_router.c"
      "$src/server/ws_pacer.c" "$src/server/ws_region.c" "$src/server/ws_composite.c"
      "$src/server/ws_shadow.c" "$src/shared/ws_wire.c")

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
	have_gcc14=1
fi

clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-clang" "$here/check.c" \
	"${core[@]}" \
	-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free
if [ "$have_gcc14" -eq 1 ]; then
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "$here/check.c" \
		"${core[@]}"
fi

"$out/check-clang"
if [ "$have_gcc14" -eq 1 ]; then
	"$out/check-gcc"
fi
