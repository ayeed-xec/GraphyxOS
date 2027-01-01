#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The sets of ranges of apfs.kext on the host, with xnu's own tree, under the address and
# undefined behaviour sanitizers.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
here=$root/Tests/host/apfs_ranges
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_ranges.XXXXXX")}

# One header of xnu, without the rest of the folder it is in.
mkdir -p "$dir/include/libkern"
cp "$root/Kernel/xnu/libkern/libkern/tree.h" "$dir/include/libkern/tree.h"

clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -g -O1 -DKERNEL_PRIVATE \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-isystem "$root/Tests/host/tmpfs_core/shim" -isystem "$dir/include" \
	-I"$root/Kernel/Extensions/apfs/src" -o "$dir/check" \
	"$here/check.c" "$root/Kernel/Extensions/apfs/src/apfs_ranges.c"
"$dir/check"
