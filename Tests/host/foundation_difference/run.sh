#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Side by side with Apple's Foundation, so it runs on macOS only. Each run builds in a fresh
# directory and never deletes the project's files.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
src="$root/Frameworks/Foundation/src"
rounds=${ROUNDS:-1000000}
linear_rounds=${LINEAR_ROUNDS:-50000}
dir=$(mktemp -d "${TMPDIR:-/tmp}/foundation_difference.XXXXXX")

export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export ASAN_OPTIONS=detect_leaks=0

flags=(-O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -fno-objc-arc
	-I"$root/Manifests/libSystem/include"
	-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fblocks)
# Trace search: compared with Apple's result record by record.
xcrun clang "${flags[@]}" -I"$src" "$here/main.m" "$src/NSCollectionDifferenceCore.c" \
	-framework Foundation -o "$dir/trace"
# Linear-space search: same edit count, and the difference applies to receiver.
xcrun clang "${flags[@]}" -DNO_TRACE=1 -DGX_TRACE_DEPTH=0UL -I"$src" "$here/main.m" \
	"$src/NSCollectionDifferenceCore.c" -framework Foundation -o "$dir/linear"

output=$("$dir/trace" "$rounds")
echo "$output"
output_linear=$("$dir/linear" "$linear_rounds")
echo "$output_linear"
case "$output" in
*", 0 failed") ;;
*) exit 1 ;;
esac
case "$output_linear" in
*", 0 failed") ;;
*) exit 1 ;;
esac
