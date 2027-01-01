#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The NOR flash code of VirtBoardPlatform's NORNVRAMController, built on the
# host with ASan and UBSan and run against a model of an Intel-command-set
# flash that follows the command sequences strictly, can fail each of them and
# can lose power at every step of a bank move (the loader's choice of the bank
# is then checked with the loader's own code).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/cfi-flash.XXXXXX")}
mkdir -p "$dir"

platform="$root/Kernel/Extensions/VirtBoardPlatform"
clang -std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"$platform/include" -I"$root/Boot/loader" \
	-o "$dir/check" \
	"$platform/src/cfi_flash.c" \
	"$platform/src/nvram_flash.c" \
	"$root/Boot/loader/nvram.c" \
	"$root/Tests/host/cfi-flash/check.c"
"$dir/check"
