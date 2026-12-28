#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The NVMe core of IONVMeFamily.kext on the host against a model of a controller,
# under the address and undefined behaviour sanitizers.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/nvme.XXXXXX")}
mkdir -p "$dir"
src=$root/Kernel/Extensions/IONVMeFamily/src

clang -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	"-fsanitize=address,undefined" -fno-sanitize-recover=all \
	-I"$src" -o "$dir/check" "$root/Tests/host/nvme/check.c" "$src/nvme.c"
"$dir/check"
