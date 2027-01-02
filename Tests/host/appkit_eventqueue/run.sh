#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds AppKit's event queue with sanitizers and checks it against the rules of its header
# and a second, simple model, with allocations that fail. Builds into BUILD_DIR, or a new
# temporary folder, and deletes nothing.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/Frameworks/AppKit/src/core"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
    -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)
# The queue's allocations go through the pasteboard suite's failing.c, which refuses the one
# the suite names.
wrap=("-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc")

clang "${warn[@]}" "${san[@]}" -I "$src" "$here/check.c" "$here/../appkit_pasteboard/failing.c" \
    "$src/eventqueue.c" \
    "${wrap[@]}" -o "$out/check"
"$out/check"
