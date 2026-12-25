#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# <corecrypto/ccder.h> as der_vm.h sees it: the same der_vm_context_t is built
# once with the shipped header and once with der_vm.h's own fallback, and the
# two layouts must agree. Host-only; the second unit is compiled without the
# corecrypto include root so __has_include takes the fallback branch.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ccder.XXXXXX")}
mkdir -p "$dir"

xnu="$root/Kernel/xnu"
flags=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion -Wmissing-prototypes -Wno-unknown-pragmas) # the vendored #pragma mark warns under GNU frontends
clang "${flags[@]}" \
	-I"$root/Tests/host/include" -I"$xnu/EXTERNAL_HEADERS" -I"$xnu/libkern" \
	-I"$root/Kernel/libcc_kext/include" \
	-o "$dir/check.o" -c "$root/Tests/host/libcc_kext_ccder/check.c"
clang "${flags[@]}" \
	-I"$root/Tests/host/include" -I"$xnu/EXTERNAL_HEADERS" -I"$xnu/libkern" \
	-o "$dir/fallback.o" -c "$root/Tests/host/libcc_kext_ccder/fallback.c"
clang -o "$dir/check" "$dir/check.o" "$dir/fallback.o"
"$dir/check"
