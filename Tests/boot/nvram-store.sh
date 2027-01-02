#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The loader's NVRAM store code on the host (Docs/design/platform-nvram.md,
# section 6): which bank of the board's flash is current and what the kernel
# is handed, for erased, damaged and hostile flash contents. Built with the
# sanitizers, since the input is bytes nobody vouches for.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/nvram-store.XXXXXX")

clang -O1 -g -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/Boot/loader" \
    -o "$WORK/nvram-store" \
    "$ROOT/Tests/boot/nvram-store.c" "$ROOT/Boot/loader/nvram.c"

"$WORK/nvram-store"
