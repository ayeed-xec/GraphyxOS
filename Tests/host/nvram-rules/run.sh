#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the access rules of ACPIPlatform's EFINVRAM for the host and checks
# them: against the tables of Kernel/xnu/iokit/Kernel/IONVRAM.cpp, read from
# the source so that the two cannot drift apart, and case by case.
# BUILD_DIR is where the binary goes (a fresh folder per run).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/nvram-rules.XXXXXX")}
mkdir -p "$dir"

platform="$root/Kernel/Extensions/ACPIPlatform"
clang -std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"$platform/include" \
	-o "$dir/check" \
	"$platform/src/nvram_rules.c" "$platform/src/efi_variables.c" \
	"$root/Tests/host/nvram-rules/check.c"
"$dir/check" "$root/Kernel/xnu/iokit"
