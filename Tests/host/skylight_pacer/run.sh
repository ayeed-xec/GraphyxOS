#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The frame pacer on the host: init rules, next refresh, wake time, begin
# window, promise movement, composed-refresh guard, divisor table, random
# jitter schedules, and the sanitizer fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
core="$root/PrivateFrameworks/SkyLight/src/server"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$core")
sources=("$here/check.c" "$core/ws_pacer.c")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

echo "skylight_pacer: building with clang -Werror, ASan+UBSan"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-clang" "${sources[@]}"

have_gcc=0
if command -v gcc-14 >/dev/null 2>&1; then
	echo "skylight_pacer: building with gcc-14 -Werror, ASan+UBSan"
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "${sources[@]}"
	have_gcc=1
fi

echo "skylight_pacer: building the pacer fuzzer"
if clang "${warn[@]}" "${inc[@]}" -DWS_PACER_FUZZ -fsanitize=fuzzer,address,undefined \
	-fno-sanitize-recover=all -o "$out/fuzz-libfuzzer" "${sources[@]}" \
	>/dev/null 2>&1; then
	echo "skylight_pacer: running libFuzzer for 3 seconds"
	"$out/fuzz-libfuzzer" -max_total_time=3 -max_len=512
else
	echo "skylight_pacer: libFuzzer unavailable; standalone fixed-seed loop"
	clang "${warn[@]}" "${san[@]}" "${inc[@]}" -DWS_PACER_FUZZ \
		-DWS_PACER_FUZZ_STANDALONE -o "$out/fuzz" "${sources[@]}"
	"$out/fuzz"
fi

if [ "$have_gcc" = 0 ]; then
	echo "skylight_pacer: PARTIAL SKIP gcc-14: not installed"
fi
"$out/check-clang"
if [ "$have_gcc" = 1 ]; then
	"$out/check-gcc"
fi
