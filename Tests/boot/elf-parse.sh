#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# parse_elf() on the host: the loader copies segments where the image says,
# so an ELF whose ranges wrap or overlap, whose VA differs from its PA, whose
# entry is not file-backed, or (x86_64) that ends above 4 GB is proven refused here
# with the regular C flags rather than only inside a QEMU smoke.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/elf-parse.XXXXXX")

# Each architecture's rules (e_machine, and the 4 GB limit S04 sets for
# x86_64 only) are compiled in, so the host builds the parser once per target.
for arch in x86_64:62u:1 aarch64:183u:0 riscv64:243u:0; do
	IFS=: read -r name machine below4g <<<"$arch"
	clang -O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld \
		-DELF_MACHINE="$machine" -DELF_BELOW_4G="$below4g" \
		-I"$ROOT/Boot/loader" \
		-o "$WORK/elf-parse-$name" \
		"$ROOT/Tests/boot/elf-parse.c" "$ROOT/Boot/loader/elf.c"
done

status=0
for name in x86_64 aarch64 riscv64; do
	"$WORK/elf-parse-$name" || status=1
done
exit "$status"
