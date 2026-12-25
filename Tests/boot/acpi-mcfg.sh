#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# acpi_pci_window() on the host: the PCI configuration window boot_args
# carries comes from the firmware's ACPI MCFG table, and a malformed table must
# be refused rather than read (S04), so the cases are built here rather than
# only inside a QEMU smoke.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/acpi-mcfg.XXXXXX")

# -no-pie: the ACPI 1.0 case stores table addresses in 32-bit fields, as real
# firmware does, so the binary's tables have to sit below 4 GiB.
clang -O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld -no-pie \
    -I"$ROOT/Boot/loader" \
    -o "$WORK/acpi-mcfg" \
    "$ROOT/Tests/boot/acpi-mcfg.c" "$ROOT/Boot/loader/acpi.c"

"$WORK/acpi-mcfg"
