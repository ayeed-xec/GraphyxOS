#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The xHCI core (Kernel/Extensions/AppleUSBXHCI/src/xhci.c) and the table of
# devices and the root hubs above it (devices.c, roothub.c) against a model of a controller, with both compilers and the sanitizers, and with endpoint rings
# of one segment (as the driver has them) and of three (so that links between
# segments and the one link that turns the cycle are walked).
#
#   BUILD_DIR   where the programs go; a fresh temporary folder otherwise
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/xhci.XXXXXX")}
mkdir -p "$dir"
src=$root/Kernel/Extensions/AppleUSBXHCI/src

pids=()
for compiler in clang gcc-14; do
	for segments in 1 3; do
		(
			"$compiler" -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
				"-fsanitize=address,undefined" -fno-sanitize-recover=all \
				-DXHCI_ENDPOINT_SEGMENTS="${segments}u" -DXHCI_OBSERVED=model_observed -I"$src" \
				-o "$dir/check-$compiler-$segments" "$root/Tests/host/xhci/check.c" "$src/xhci.c" "$src/devices.c" "$src/roothub.c"
			"$dir/check-$compiler-$segments" >"$dir/out-$compiler-$segments.txt"
		) &
		pids+=("$!")
	done
done
status=0
for pid in "${pids[@]}"; do
	wait "$pid" || status=1
done
for compiler in clang gcc-14; do
	for segments in 1 3; do
		while IFS= read -r line; do
			printf '%s, %s segments: %s\n' "$compiler" "$segments" "$line"
		done <"$dir/out-$compiler-$segments.txt"
	done
done
[ "$status" -eq 0 ] || exit 1
echo "xhci: both compilers, rings of 1 and 3 segments, 0 failed"
