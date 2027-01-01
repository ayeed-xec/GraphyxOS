#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The firmware variable code EFINVRAM stands on, built on the host with ASan
# and UBSan: names, GUIDs, values and the walk over the firmware's list, each
# against a firmware that answers with what the specification says and with
# what it forbids.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/efi-variables.XXXXXX")}
mkdir -p "$dir"

platform="$root/Kernel/Extensions/ACPIPlatform"
clang -std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"$platform/include" \
	-o "$dir/check" \
	"$platform/src/efi_variables.c" \
	"$platform/src/efi_memory_store.c" \
	"$root/Tests/host/efi-variables/check.c"
"$dir/check"
