#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ASan/UBSan randomized-invariant lane for Kernel/libcc_kext.
#
# The instrumented build uses the first of gcc or clang that can link a
# sanitizer runtime: gcc's runtimes are installed here, while this host has no
# clang compiler-rt (libclang_rt.asan). clang is still asked to compile the
# library with the project's strict warning set afterwards, so a fix cannot
# regress that. Where no compiler can link a runtime the script says so and
# exits; LIBCC_REQUIRE_TOOLCHAIN=1 makes that a failure.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-"$root/.scratch/libcc_kext_sanitize/run.$$"}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# Pick a compiler that can actually link the sanitizer runtime; the pinned
# gates image carries none, so the environment check is explicit. The CI
# matrix sets LIBCC_REQUIRE_TOOLCHAIN=1, where a missing compiler is a
# failure, not a skip.
san_cc=${SANITIZE_CC:-}
if [ -z "$san_cc" ]; then
	for candidate in gcc clang; do
		command -v "$candidate" >/dev/null 2>&1 || continue
		if printf 'int main(void) { return 0; }\n' |
			"$candidate" -x c -fsanitize=address,undefined -o "$dir/sanprobe" - >/dev/null 2>&1; then
			san_cc=$candidate
			break
		fi
	done
fi
if [ -z "$san_cc" ]; then
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "libcc_kext_sanitize: a compiler with an ASan/UBSan runtime is required here" >&2
		exit 1
	fi
	echo "libcc_kext_sanitize: SKIP: no compiler with an ASan/UBSan runtime"
	exit 0
fi

"$san_cc" -std=gnu11 -O1 -g -Wall -Wextra \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-fno-omit-frame-pointer \
	-I"$library/include" \
	-o "$dir/fuzz" \
	"${units[@]}" "$root/Tests/host/libcc_kext_sanitize/fuzz.c"

# Leak checking has no runtime on Darwin, and ASan refuses the option there.
asan_opts=abort_on_error=1
if [ "$(uname -s)" != Darwin ]; then
	asan_opts="detect_leaks=1:$asan_opts"
fi

ASAN_OPTIONS=$asan_opts \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
	"$dir/fuzz"

# The library must keep compiling with the project's clang warning bar.
if command -v clang >/dev/null 2>&1; then
	clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-I"$library/include" -fsyntax-only "${units[@]}"
fi
