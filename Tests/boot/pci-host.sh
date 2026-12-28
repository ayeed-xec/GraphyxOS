#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The loader's PCI host bridge on the host, under the sanitizers: the resource
# descriptors come from the firmware, and a malformed list must be refused.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/pci-host.XXXXXX")

clang -O1 -g -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/Boot/loader" -I"$ROOT/Boot/include" \
    -o "$WORK/pci-host" \
    "$ROOT/Tests/boot/pci-host.c" "$ROOT/Boot/loader/pci.c" "$ROOT/Boot/loader/dtree.c"

"$WORK/pci-host"
