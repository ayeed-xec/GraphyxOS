#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/foundation_decimal.XXXXXX")}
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
	echo "foundation_decimal: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi

warnings=(-Wall -Wextra -Werror -Wshadow -Wconversion)
if ! printf '#ifndef __clang__\n#error\n#endif\n' | "$cc" -x c -E - >/dev/null 2>&1; then
	warnings+=(-Wno-maybe-uninitialized)
fi

"$cc" -std=gnu11 -O1 -g "${warnings[@]}" \
	-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
	-I "$root/Frameworks/Foundation/src" -o "$dir/test_decimal" \
	"$root/Frameworks/Foundation/src/Decimal.c" \
	"$root/Tests/host/foundation_decimal/test_decimal.c" -lm
ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
	"$dir/test_decimal" "${ROUNDS:-100000}" "${SEED:-1}"
