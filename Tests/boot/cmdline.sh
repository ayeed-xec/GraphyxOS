#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# cmdline_from_utf16() on the host: OVMF boots the smoke images with no
# LoadOptions, so the conversion from the firmware's UTF-16 arguments into
# boot_args.CommandLine is proven here with the regular C flags.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/cmdline.XXXXXX")

clang -O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
    -I"$ROOT/Boot/loader" \
    -o "$WORK/cmdline" \
    "$ROOT/Tests/boot/cmdline.c" "$ROOT/Boot/loader/cmdline.c"

"$WORK/cmdline"
