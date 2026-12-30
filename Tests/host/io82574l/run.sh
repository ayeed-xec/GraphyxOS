#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The 82574L core on the host against a model of the card: descriptor and
# length validation, reordered completions, hang, reset, removed card, with
# address and undefined sanitizers, clang and gcc-14 -Werror, and the receive
# fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
core="$root/Kernel/Extensions/IO82574L/src"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$core" -I "$here")
sources=("$here/check.c" "$here/model.c" "$core/e82574.c")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

echo "io82574l: building with clang -Werror, ASan+UBSan"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check" "${sources[@]}"
"$out/check"

if command -v gcc-14 >/dev/null 2>&1; then
	echo "io82574l: building with gcc-14 -Werror, ASan+UBSan"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" \
		"${sources[@]}"
	"$out/check-gcc"
else
	echo "io82574l: gcc-14 not installed; gcc-14 -Werror build skipped"
fi

echo "io82574l: building the receive fuzzer"
fuzz_sources=("$here/fuzz.c" "$here/model.c" "$core/e82574.c")
if clang "${warn[@]}" "${inc[@]}" -fsanitize=fuzzer,address,undefined \
	-fno-sanitize-recover=all -o "$out/fuzz-libfuzzer" \
	"${fuzz_sources[@]}" >/dev/null 2>&1; then
	echo "io82574l: running libFuzzer (5000 runs)"
	"$out/fuzz-libfuzzer" -runs=5000 -max_len=512
else
	echo "io82574l: libFuzzer runtime unavailable; standalone sanitizer fuzz"
	clang "${warn[@]}" "${san[@]}" -DE82574_FUZZ_STANDALONE "${inc[@]}" \
		-o "$out/fuzz" "${fuzz_sources[@]}"
	"$out/fuzz" 5000
fi
