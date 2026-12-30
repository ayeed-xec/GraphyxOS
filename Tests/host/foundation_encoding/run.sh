#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Fuzz Foundation's reader of Objective-C type encodings
# (Frameworks/Foundation/src/TypeEncoding.c) under ASan and UBSan: random types
# whose layout is known, and the same texts damaged. ROUNDS sets how many.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/foundation_encoding.XXXXXX")}
mkdir -p "$dir"

cc=${SANITIZE_CC:-}
if [ -z "$cc" ]; then
	for candidate in clang gcc; do
		command -v "$candidate" >/dev/null 2>&1 || continue
		if printf 'int main(void) { return 0; }\n' |
			"$candidate" -x c -fsanitize=address,undefined -o "$dir/sanprobe" - >/dev/null 2>&1; then
			cc=$candidate
			break
		fi
	done
fi
if [ -z "$cc" ]; then
	echo "foundation_encoding: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi

"$cc" -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
	-I "$root/Frameworks/Foundation/src" -o "$dir/test_encoding" \
	"$root/Frameworks/Foundation/src/TypeEncoding.c" \
	"$root/Tests/host/foundation_encoding/test_encoding.c"
ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
	"$dir/test_encoding" "${ROUNDS:-200000}"
