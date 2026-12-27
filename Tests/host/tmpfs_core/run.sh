#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The core of tmpfs.kext on the host, with xnu's own Unicode code for names, under
# the address and undefined behaviour sanitizers.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
here=$root/Tests/host/tmpfs_core
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/tmpfs_core.XXXXXX")}
mkdir -p "$dir"

# Two headers of xnu, without the rest of the folders they are in.
mkdir -p "$dir/include/sys" "$dir/include/libkern"
cp "$root/Kernel/xnu/bsd/sys/unicode.h" "$dir/include/sys/unicode.h"
cp "$root/Kernel/xnu/libkern/libkern/tree.h" "$dir/include/libkern/tree.h"

common=(-g -O1 -DKERNEL_PRIVATE "-fsanitize=address,undefined" -fno-sanitize-recover=all
	-isystem "$here/shim" -isystem "$dir/include")
clang -std=gnu11 -w "${common[@]}" -c -o "$dir/unicode.o" \
	"$root/Kernel/xnu/bsd/vfs/vfs_unicode.c"
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion "${common[@]}" \
	-I"$root/Kernel/Extensions/tmpfs/src" -pthread -o "$dir/check" \
	"$here/check.c" "$root/Kernel/Extensions/tmpfs/src/tmpfs_store.c" \
	"$root/Kernel/Extensions/tmpfs/src/tmpfs_directory.c" "$dir/unicode.o"
"$dir/check"
