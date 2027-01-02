#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Where NSMethodSignature puts arguments (MethodFrame.c) and the assembly that calls with them
# and receives forwarded messages (NSInvocationTrampoline.c), without Foundation: check.c and
# unwind.cc say what is checked. Under ASan and UBSan; each run builds in a fresh directory.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
src="$root/Frameworks/Foundation/src"
if [ -n "${BUILD_DIR:-}" ]; then
	mkdir -p "$BUILD_DIR"
	dir=$(mktemp -d "$BUILD_DIR/run.XXXXXX")
else
	mkdir -p "$root/.scratch/foundation_frame"
	dir=$(mktemp -d "$root/.scratch/foundation_frame/run.XXXXXX")
fi

export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export ASAN_OPTIONS=detect_leaks=0:abort_on_error=1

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
	echo "foundation_frame: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi
case $cc in
*clang*) cxx=${cc/clang/clang++} ;;
*) cxx=${cc/gcc/g++} ;;
esac

flags=(-O1 -g -Wall -Wextra -Werror -I"$src" -fsanitize=address,undefined
	-fno-sanitize-recover=all -fno-omit-frame-pointer)
"$cc" -std=gnu11 "${flags[@]}" -c "$src/MethodFrame.c" -o "$dir/frame.o"
"$cc" -std=gnu11 "${flags[@]}" -c "$src/NSInvocationTrampoline.c" -o "$dir/trampoline.o"
"$cc" -std=gnu11 "${flags[@]}" "$here/check.c" "$dir/frame.o" "$dir/trampoline.o" -o "$dir/check"

# The trampoline exists for the processors GRAPHYX runs on; an exception through it needs a
# C++ compiler as well.
case $(uname -m) in
x86_64 | arm64 | aarch64)
	if command -v "$cxx" >/dev/null 2>&1 &&
		"$cxx" -std=c++17 "${flags[@]}" "$here/unwind.cc" "$dir/trampoline.o" -o "$dir/unwind" 2>"$dir/unwind.log"; then
		"$dir/unwind"
	else
		echo "foundation_frame: PARTIAL SKIP unwind: no C++ compiler that links with $cc's sanitizers"
	fi
	;;
*) echo "foundation_frame: PARTIAL SKIP unwind: no trampoline for $(uname -m)" ;;
esac

"$dir/check"
