#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The loader's video.c on the host, under the sanitizers: boot_args.Video and the
# /framebuffer node are the firmware's GOP mode (S04, ADR-613), and the modes that
# must not be handed over are not visible from a smoke that only boots QEMU.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/video.XXXXXX")

clang -O1 -g -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/Boot/loader" -I"$ROOT/Boot/include" \
    -o "$WORK/video" \
    "$ROOT/Tests/boot/video.c" "$ROOT/Boot/loader/video.c" "$ROOT/Boot/loader/dtree.c"

"$WORK/video"
