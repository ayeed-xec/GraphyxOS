#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test of getsectiondata() (Manifests/libdyld/getsectiondata.c) under
# ASan and UBSan: found sections, misses, dylib and executable slides, and
# malformed load commands that must not be read past. Docs/spec/getsectiondata.md.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/getsectiondata.XXXXXX")}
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
	echo "getsectiondata: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi

"$cc" -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -Wconversion \
	-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
	-I "$root/Tests/host/getsectiondata/include" \
	-I "$root/Manifests/libSystem-headers/include" \
	-o "$dir/test_getsectiondata" \
	"$root/Manifests/libdyld/getsectiondata.c" "$root/Tests/host/getsectiondata/test_getsectiondata.c"
ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
	"$dir/test_getsectiondata"
