#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The stack that the RSA operations of Kernel/libcc_kext use, with clang and,
# where it is installed, gcc 14: see check.c. kernel.c has the operations that
# raise to a power modulo the whole modulus, in the kernel's build.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_stack.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

stack()
{
	"$1" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow \
		-I"$library/include" -o "$dir/$1" "${units[@]}" \
		"$root/Tests/host/libcc_kext_stack/check.c"
	"$dir/$1"
	# The same sources as the kernel compiles them, for its longest modulus.
	"$1" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -DKERNEL -D__KERNEL__ \
		-I"$library/include" -o "$dir/$1-kernel" "${units[@]}" \
		"$root/Tests/host/libcc_kext_stack/kernel.c"
	"$dir/$1-kernel"
}

if command -v gcc-14 >/dev/null 2>&1; then
	stack gcc-14
else
	echo "libcc_kext_stack: PARTIAL SKIP gcc-14: not installed"
fi
stack clang
