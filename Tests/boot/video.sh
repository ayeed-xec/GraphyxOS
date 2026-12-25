#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# video_from_gop() and video_init() on the host: boot_args.Video is the
# firmware's GOP mode (S04), and the modes that must not be handed over are not
# visible from a smoke that only boots QEMU.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/video.XXXXXX")

clang -O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
    -I"$ROOT/Boot/loader" -I"$ROOT/Boot/include" \
    -o "$WORK/video" \
    "$ROOT/Tests/boot/video.c" "$ROOT/Boot/loader/video.c"

"$WORK/video"
