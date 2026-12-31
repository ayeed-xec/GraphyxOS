#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The virtio-gpu core on the host against a model of the device that can lie,
# fall silent, disappear and work in any order (ADR-614): clang and gcc-14 with
# -Werror, address and undefined sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
core="$(cd "$here/../../.." && pwd)/Kernel/Extensions/VirtIOGPU/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

for compiler in clang gcc-14; do
	if ! command -v "$compiler" >/dev/null 2>&1; then
		echo "virtio_gpu: $compiler not installed; skipped"
		continue
	fi
	"$compiler" -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$core" -I "$here" -o "$out/check-$compiler" \
		"$here/check.c" "$here/model.c" "$core/virtio_gpu.c"
	"$out/check-$compiler"
done
