#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The reader of Objective-C type strings behind NSMethodSignature (NSMethodSignatureParse.c),
# without Foundation: check.c says what is checked. Under ASan, UBSan and the leak check; each
# run builds in a fresh directory.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
src="$root/Frameworks/Foundation/src"
if [ -n "${BUILD_DIR:-}" ]; then
	mkdir -p "$BUILD_DIR"
	dir=$(mktemp -d "$BUILD_DIR/run.XXXXXX")
else
	mkdir -p "$root/.scratch/foundation_signature_parse"
	dir=$(mktemp -d "$root/.scratch/foundation_signature_parse/run.XXXXXX")
fi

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
	echo "foundation_signature_parse: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi

export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
# The leak check is part of ASan where the host has it (not on a Mac); check.c counts what the
# parser leaves allocated on every host.
leaks=0
if printf 'int main(void) { return 0; }\n' |
	"$cc" -x c -fsanitize=address -o "$dir/leakprobe" - >/dev/null 2>&1 &&
	ASAN_OPTIONS=detect_leaks=1 "$dir/leakprobe" >/dev/null 2>&1; then
	leaks=1
else
	echo "foundation_signature_parse: PARTIAL SKIP leak check of the sanitizer: not on this host"
fi
export ASAN_OPTIONS=detect_leaks=$leaks:abort_on_error=1

flags=(-O1 -g -Wall -Wextra -Werror -I"$src" -fsanitize=address,undefined
	-fno-sanitize-recover=all -fno-omit-frame-pointer)
"$cc" -std=gnu11 "${flags[@]}" -Dmalloc=no_malloc_in_the_parser -Dcalloc=check_calloc -Dfree=check_free \
	-c "$src/NSMethodSignatureParse.c" -o "$dir/parse.o"
"$cc" -std=gnu11 "${flags[@]}" "$here/check.c" "$dir/parse.o" -o "$dir/check"

"$dir/check"
