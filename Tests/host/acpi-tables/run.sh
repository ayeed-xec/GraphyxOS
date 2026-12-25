#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The ACPI table reader and CMOS calendar ACPIPlatform uses, built on the host
# with ASan and UBSan so a read past a table map fails the suite.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/acpi-tables.XXXXXX")}
mkdir -p "$dir"

platform="$root/Kernel/Extensions/ACPIPlatform"
clang -std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"$platform/include" \
	-o "$dir/check" \
	"$platform/src/acpi_tables.c" "$platform/src/cmos_time.c" \
	"$root/Tests/host/acpi-tables/check.c"
"$dir/check"
