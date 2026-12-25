#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The four out-of-line routines the freestanding corecrypto dylib needs, from
# the source the dylib is built from. The implementation is compiled with the
# define the dylib's manifest sets and under its own symbol names, so the
# harness keeps libc's copies and no definition is interposed on the C library.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_mem.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
renames="-Dmemcpy=test_memcpy -Dmemmove=test_memmove -Dmemset=test_memset -Dmemcmp=test_memcmp"

clang -std=gnu11 -O2 -fno-builtin -Wall -Wextra -Werror -Wshadow -Wconversion \
	-DCCGLUE_FREESTANDING=1 $renames \
	-I"$library/include" \
	-c "$library/src/glue/mem_primitives.c" -o "$dir/mem_primitives.o"

clang -std=gnu11 -O2 -fno-builtin -Wall -Wextra -Werror -Wshadow -Wconversion \
	-o "$dir/check" \
	"$dir/mem_primitives.o" "$root/Tests/host/libcc_kext_mem/check.c"

"$dir/check"
