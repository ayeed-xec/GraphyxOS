#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Two legs. The first runs on any host: the search of NSCollectionDifferenceCore.c, with the
# trace and in linear space, against what a difference is (core.c), and on long arrays with
# its callbacks and its memory counted (large.c), under ASan and UBSan. The second needs a Mac:
# the same search beside Apple's -differenceFromArray: (main.m).
# Each run builds in a fresh directory.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
src="$root/Frameworks/Foundation/src"
if [ -n "${BUILD_DIR:-}" ]; then
	mkdir -p "$BUILD_DIR"
	dir=$(mktemp -d "$BUILD_DIR/run.XXXXXX")
else
	mkdir -p "$root/.scratch/foundation_difference"
	dir=$(mktemp -d "$root/.scratch/foundation_difference/run.XXXXXX")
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
	echo "foundation_difference: no compiler with an ASan/UBSan runtime" >&2
	exit 1
fi

flags=(-O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -I"$src"
	-I"$root/Manifests/libSystem/include"
	-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

# With no trace at all gcc sees that a length is never below the depth.
if ! printf '#ifndef __clang__\n#error\n#endif\n' | "$cc" -x c -E - >/dev/null 2>&1; then
	flags+=(-Wno-type-limits)
fi

"$cc" -std=gnu11 "${flags[@]}" "$here/core.c" "$src/NSCollectionDifferenceCore.c" -o "$dir/core"
"$cc" -std=gnu11 "${flags[@]}" -DDIFFERENCE_TRACE_DEPTH=0UL "$here/core.c" \
	"$src/NSCollectionDifferenceCore.c" -o "$dir/core-linear"
"$dir/core-linear" "${CORE_ROUNDS:-200000}" "${SEED:-1}" >"$dir/core-linear.txt" || {
	cat "$dir/core-linear.txt"
	echo "foundation_difference: the linear search FAILED"
	exit 1
}

# Long arrays, deep searches, callback counts and memory: the core with its allocator calls
# renamed to the counting ones of large.c.
"$cc" -std=gnu11 "${flags[@]}" -Dmalloc=counted_malloc -Dcalloc=counted_calloc \
	-Drealloc=counted_realloc -Dfree=counted_free -c "$src/NSCollectionDifferenceCore.c" \
	-o "$dir/core-counted.o"
"$cc" -std=gnu11 "${flags[@]}" "$here/large.c" "$dir/core-counted.o" -o "$dir/large"
"$dir/large" >"$dir/large.txt" || {
	cat "$dir/large.txt"
	echo "foundation_difference: the large cases FAILED"
	exit 1
}
cat "$dir/large.txt"

if [ "$(uname -s)" = Darwin ]; then
	rounds=${ROUNDS:-1000000}
	linear_rounds=${LINEAR_ROUNDS:-50000}
	# Trace search: compared with Apple's result record by record.
	xcrun clang "${flags[@]}" -fno-objc-arc -fblocks "$here/main.m" \
		"$src/NSCollectionDifferenceCore.c" -framework Foundation -o "$dir/trace"
	# Linear-space search: same edit count, and the difference applies to receiver.
	xcrun clang "${flags[@]}" -fno-objc-arc -fblocks -DNO_TRACE=1 -DDIFFERENCE_TRACE_DEPTH=0UL \
		"$here/main.m" "$src/NSCollectionDifferenceCore.c" -framework Foundation -o "$dir/linear"
	for leg in "trace $rounds" "linear $linear_rounds"; do
		# shellcheck disable=SC2086
		set -- $leg
		output=$("$dir/$1" "$2") || true
		echo "beside macOS, $1: $output"
		case "$output" in
		*", 0 failed") ;;
		*) exit 1 ;;
		esac
	done
else
	echo "foundation_difference: PARTIAL SKIP apple: the comparison with Apple's Foundation needs a Mac"
fi

# The verdict of test.toml is the line core.c prints last.
"$dir/core" "${CORE_ROUNDS:-200000}" "${SEED:-1}"
