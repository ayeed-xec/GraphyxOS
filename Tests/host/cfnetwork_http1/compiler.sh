# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by the cfnetwork suites, with $root and $dir set. Sets `build`, the
# compiler command with ASan, UBSan and the warnings of these suites.
# SANITIZE_CC names the compiler; else the first that has the runtimes. None
# is a failure, not a skip.

: "${root:?}" "${dir:?}"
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
	echo "cfnetwork: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi
build=("$cc" -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -Wconversion
	"-fsanitize=address,undefined" -fno-sanitize-recover=all -fno-omit-frame-pointer
	-I "$root/Frameworks/CFNetwork/src")
if ! printf '#ifndef __clang__\n#error\n#endif\n' | "$cc" -x c -E - >/dev/null 2>&1; then
	build+=(-Wno-maybe-uninitialized)
fi
export ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
