# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by the quartzcore suites, which set `name` and `sources` (files of
# Frameworks/QuartzCore/src). Builds check.c with them, strict and sanitized, with
# clang and gcc-14, into a fresh directory, and runs it.

root="$(cd "$here/../../.." && pwd)"
core="$root/Frameworks/QuartzCore/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

files=("$here/check.c")
for file in "${sources[@]}"; do
	files+=("$core/$file")
done
inc=(-I "$core/model" -I "$here/../quartzcore_common")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

echo "$name: building with clang -Werror, ASan+UBSan"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-clang" "${files[@]}" -lm
if command -v gcc-14 >/dev/null 2>&1; then
	echo "$name: building with gcc-14 -Werror, ASan+UBSan"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "${files[@]}" -lm
	"$out/check-gcc"
else
	echo "$name: PARTIAL SKIP gcc-14: not installed"
fi
"$out/check-clang" | tee "$out/last-line"
if [ -f "$here/bench.c" ]; then
	clang -std=gnu11 -O2 -DNDEBUG "${inc[@]}" -o "$out/bench" "$here/bench.c" "${files[@]:1}" -lm
	"$out/bench"
	# The last line is the one that is compared.
	tail -n 1 "$out/last-line"
fi
