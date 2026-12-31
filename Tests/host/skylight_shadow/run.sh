#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Window shadows on the host: tiles, the look's rules, bounds limits, allocation
# failure and a composed picture, with address and undefined sanitizers, clang
# and gcc-14 -Werror, and the fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/PrivateFrameworks/SkyLight/src/server"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$src" -I "$here")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=("-fsanitize=address,undefined" -fno-sanitize-recover=all)
sources=("$here/check.c" "$src/ws_shadow.c" "$src/ws_composite.c" "$src/ws_region.c" "$src/ws_cover.c")

echo "skylight_shadow: building and running the fuzzer"
if clang "${warn[@]}" "${inc[@]}" -DWS_SHADOW_FUZZ_LIB \
	-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	-o "$out/fuzz-libfuzzer" "${sources[@]}" >/dev/null 2>&1; then
	echo "skylight_shadow: running libFuzzer (2 seconds)"
	"$out/fuzz-libfuzzer" -max_total_time=2 -max_len=64 >/dev/null
else
	echo "skylight_shadow: libFuzzer runtime unavailable; standalone sanitizer fuzz"
	clang "${warn[@]}" "${san[@]}" -DWS_SHADOW_FUZZ_STANDALONE "${inc[@]}" \
		-o "$out/fuzz" "${sources[@]}"
	"$out/fuzz"
fi

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
	have_gcc14=1
	echo "skylight_shadow: building with gcc-14 -Werror, ASan+UBSan"
	gcc-14 "${warn[@]}" "${san[@]}" -Dmalloc=shadow_test_malloc "${inc[@]}" \
		-c "$src/ws_shadow.c" -o "$out/shadow-gcc.o"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" \
		-c "$here/check.c" -o "$out/check-gcc.o"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" \
		-c "$src/ws_composite.c" -o "$out/composite-gcc.o"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" \
		-c "$src/ws_region.c" -o "$out/region-gcc.o"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" \
		-c "$src/ws_cover.c" -o "$out/cover-gcc.o"
	gcc-14 "${san[@]}" -o "$out/check-gcc" "$out/check-gcc.o" "$out/shadow-gcc.o" \
		"$out/composite-gcc.o" "$out/region-gcc.o" "$out/cover-gcc.o"
else
	echo "skylight_shadow: PARTIAL SKIP gcc-14: not installed"
fi

echo "skylight_shadow: building with clang -Werror, ASan+UBSan"
clang "${warn[@]}" "${san[@]}" -Dmalloc=shadow_test_malloc "${inc[@]}" \
	-c "$src/ws_shadow.c" -o "$out/shadow.o"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -c "$here/check.c" -o "$out/check.o"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" \
	-c "$src/ws_composite.c" -o "$out/composite.o"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -c "$src/ws_region.c" -o "$out/region.o"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -c "$src/ws_cover.c" -o "$out/cover.o"
clang "${san[@]}" -o "$out/check" "$out/check.o" "$out/shadow.o" "$out/composite.o" \
	"$out/region.o" "$out/cover.o"

if [ "$have_gcc14" = 1 ]; then
	"$out/check-gcc"
fi
"$out/check"
