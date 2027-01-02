#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The loader's x86_64 hand-off arithmetic on the host: kernel placement
# against a memory map, the arena layout, virtual addresses for the firmware's
# runtime regions and the SetVirtualAddressMap call, the TSC and bus
# frequencies with their error bounds, the random seed, the kernel's slide, and the device tree
# builder (Docs/BootArgs.md). The smokes run the same code against OVMF.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/handoff-units.XXXXXX")

clang -O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
    -I"$ROOT/Boot/loader" -I"$ROOT/Boot/include" \
    -o "$WORK/handoff-units" \
    "$ROOT/Tests/boot/handoff-units.c" \
    "$ROOT/Boot/loader/placement.c" "$ROOT/Boot/loader/runtime.c" "$ROOT/Boot/loader/slide.c" \
    "$ROOT/Boot/loader/tsc.c" "$ROOT/Boot/loader/rng.c" "$ROOT/Boot/loader/dtree.c" \
    "$ROOT/Boot/loader/acpi.c"

"$WORK/handoff-units"
