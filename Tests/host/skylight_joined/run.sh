#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WS-11: both halves joined in one process. The client's bytes go into the server, the
# server's bytes into the client; a reference compositor drawn from the ws_composite.h
# formula alone checks the picture; the server is restarted at every message of the script;
# a benchmark prints its measured round time. Sanitizers on.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/PrivateFrameworks/SkyLight/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$src" -I "$src/server" -I "$src/client" -I "$src/shared")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
	-Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

core=("$src/server/ws_server.c"
	"$src/server/ws_scene.c"
	"$src/server/ws_router.c"
	"$src/server/ws_pacer.c"
	"$src/server/ws_region.c"
	"$src/server/ws_composite.c"
	"$src/server/ws_shadow.c"
	"$src/client/ws_client.c"
	"$src/shared/ws_wire.c")

clang -o "$out/check" "${warn[@]}" "${san[@]}" "${inc[@]}" "$here/check.c" "${core[@]}" -lpthread

# Quiet runs print the picture probes and the bench line; the expect line is last.
"$out/check"
