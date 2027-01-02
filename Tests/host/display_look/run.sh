#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What smoke-display looks at the screen with, on the host: it must keep up with
# a kernel that says a lot just before the first picture, and when something is
# wrong it must save what the kernel said without hiding the error.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"
# The name of a socket is short, so it is not below the build folder.
machine=$(mktemp -d)

clang -std=gnu11 -O2 -Wall -Wextra -Werror -I "$root/Kernel/xnu/osfmk/console" \
	-o "$out/look" "$root/Tests/boot/display/look.c"
clang -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	-fno-sanitize-recover=all -o "$out/check" "$here/check.c"
"$out/check" "$out/look" "$machine"
