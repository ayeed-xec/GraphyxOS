#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libamfi on the host: the query reaches the policy by its name and call, hands
# back what the policy allows, and allows nothing when the call fails
# (Docs/spec/libamfi.md). The policy's own decision is Tests/host/image4.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libamfi.XXXXXX")}
mkdir -p "$dir"
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I "$root/Libraries/libamfi/include" -I "$root/Kernel/Extensions/Image4/include" \
	-D__mac_syscall=test_mac_syscall \
	"$root/Libraries/libamfi/amfi.c" "$root/Tests/host/libamfi/test_amfi.c" -o "$dir/test_amfi"
"$dir/test_amfi"
