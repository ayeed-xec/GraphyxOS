#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The window server wire format on the host: hand-written bytes, round trips of every
# message and change, every cut length, unused bytes, limits, refusals and the fuzzer,
# with address and undefined sanitizers and clang plus gcc-14 where installed.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
shared="$root/PrivateFrameworks/SkyLight/src/shared"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$shared" -I "$here")
sources=("$here/check.c" "$shared/ws_wire.c")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
	have_gcc14=1
fi

clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-clang" "${sources[@]}"
if [ "$have_gcc14" -eq 1 ]; then
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "${sources[@]}"
else
	echo "skylight_wire: PARTIAL SKIP gcc-14: not installed"
fi

fuzz_sources=("$here/fuzz.c" "$shared/ws_wire.c")
if clang "${warn[@]}" "${inc[@]}" -fsanitize=fuzzer,address,undefined \
	-fno-sanitize-recover=all -o "$out/fuzz-libfuzzer" "${fuzz_sources[@]}" \
	>/dev/null 2>&1; then
	"$out/fuzz-libfuzzer" -max_total_time=3 -max_len=1024 -print_final_stats=0 \
		>/dev/null
else
	clang "${warn[@]}" "${san[@]}" -DSKYLIGHT_FUZZ_STANDALONE "${inc[@]}" \
		-o "$out/fuzz" "${fuzz_sources[@]}"
	"$out/fuzz"
fi

"$out/check-clang"
if [ "$have_gcc14" -eq 1 ]; then
	"$out/check-gcc"
fi
