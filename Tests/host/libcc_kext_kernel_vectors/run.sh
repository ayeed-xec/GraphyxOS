#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The library as the kernel has it uses no vector register (ADR-680). Builds it with the flags
# of Manifests/libcc_kext for x86_64 and runs each kind of algorithm between two looks at the
# registers. Only x86_64: the arm64 kernel saves them at every entry.
set -euo pipefail

if [[ $(uname -m) != x86_64 ]]; then
	echo "libcc_kext_kernel_vectors: SKIP: the host is not x86_64"
	exit 77
fi
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_kernel_vectors.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-DKERNEL -D__KERNEL__ -mno-red-zone -mno-implicit-float -fno-builtin \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_kernel_vectors/check.c"
"$dir/check"
