#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# parse_macho() on the host: the boot loader runs before there is a kernel
# to report a bad image, so the malformed Mach-O cases are proven here (BUG-02,
# BUG-24) with the regular C flags rather than only inside a QEMU smoke.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/macho-parse.XXXXXX")

# The gate image links with LLVM's lld; an Apple clang on a development Mac
# rejects -fuse-ld=lld outright, so ask for it only where it works.
CC=${CC:-clang}
LDFLAGS=()
printf 'int main(void){ return 0; }\n' > "$WORK/probe.c"
if "$CC" "$WORK/probe.c" -fuse-ld=lld -o "$WORK/probe" >/dev/null 2>&1; then
    LDFLAGS+=(-fuse-ld=lld)
fi

# The cases below build x86_64 images, so the parser must carry the x86_64
# rule: on an arm64 Mac that means asking clang for the other slice.
ARCH=()
if [ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ]; then
    ARCH=(-arch x86_64)
fi

"$CC" -O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror \
    "${LDFLAGS[@]+"${LDFLAGS[@]}"}" "${ARCH[@]+"${ARCH[@]}"}" \
    -I"$ROOT/Boot/loader" \
    -o "$WORK/macho-parse" \
    "$ROOT/Tests/boot/macho-parse.c" "$ROOT/Boot/loader/macho.c"

"$WORK/macho-parse"
