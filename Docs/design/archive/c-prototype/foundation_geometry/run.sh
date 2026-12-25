#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# NSGeometry (Frameworks/Foundation) behaviour on the host: the rectangle
# algebra Foundation puts under AppKit, compiled with CoreGraphics so the NS
# wrappers resolve against the same objects an app links.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/foundation_geometry.XXXXXX")}
mkdir -p "$dir"

clang -std=c11 -Wall -Wextra -Werror -Wshadow \
	-I"$root/Frameworks/CoreGraphics/include" \
	-I"$root/Frameworks/Foundation/include" \
	-I"$root/Libraries/libSystem/include" \
	-o "$dir/check" \
	"$root/Frameworks/CoreGraphics/src/CGGeometry.c" \
	"$root/Frameworks/Foundation/src/NSGeometry.c" \
	"$root/Tests/host/foundation_geometry/check.c"
"$dir/check"
