#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The NOR flash code of VirtBoardPlatform's NORNVRAMController, built on the
# host with ASan and UBSan and run against a model of an Intel-command-set
# flash that follows the command sequences strictly and can fail each of them.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/cfi-flash.XXXXXX")}
mkdir -p "$dir"

platform="$root/Kernel/Extensions/VirtBoardPlatform"
clang -std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"$platform/include" \
	-o "$dir/check" \
	"$platform/src/cfi_flash.c" \
	"$root/Tests/host/cfi-flash/check.c"
"$dir/check"
