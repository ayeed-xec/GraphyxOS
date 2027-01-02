#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The font parser on the host: fonts made by hand against numbers worked out by hand,
# each limit at its value and one past it, every cut length, the same bits everywhere,
# and a short run of the fuzzer, with address and undefined sanitizers and clang plus
# gcc-14 where installed, and threads that share a face under the thread sanitizer.
# fuzz.sh does the long runs.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
parser="$root/PrivateFrameworks/FontServices"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$parser/include" -I "$parser/src" -I "$root/Tests/probes/coretext")
warn=(-std=gnu11 -g -O1 -ffp-contract=off -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all -pthread)

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
	have_gcc14=1
fi

clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-clang" "$here/check.c" \
	"$parser"/src/*.c -lm
if [ "$have_gcc14" -eq 1 ]; then
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "$here/check.c" \
		"$parser"/src/*.c -lm
else
	echo "fontparser: PARTIAL SKIP gcc-14: not installed"
fi

clang "${warn[@]}" "${san[@]}" -DFUZZ_STANDALONE "${inc[@]}" -o "$out/fuzz" "$here/fuzz.c" \
	"$parser"/src/*.c -lm
"$out/fuzz" run 5

# The clang of some images comes without the thread sanitizer's runtime.
threads=1
if ! printf 'int main(void) { return 0; }\n' |
	clang -x c -fsanitize=thread -o "$out/tsan-probe" - >/dev/null 2>&1; then
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "fontparser: clang must link a ThreadSanitizer runtime here" >&2
		exit 1
	fi
	echo "fontparser: PARTIAL SKIP tsan: clang links no ThreadSanitizer runtime here"
	threads=0
fi

if [ "$threads" -eq 1 ]; then
	clang "${warn[@]}" -fsanitize=thread -pthread "${inc[@]}" -o "$out/check-threads" \
		"$here/check.c" "$parser"/src/*.c -lm
	"$out/check-threads" threads
fi

"$out/check-clang"
if [ "$have_gcc14" -eq 1 ]; then
	"$out/check-gcc"
fi
