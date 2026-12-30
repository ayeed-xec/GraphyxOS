#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The client half of the window server on the host: greet and welcome, requests and replies,
# changes and commits, surfaces and their release, notices, the crash of the connection, the
# restore steps, garbage, and allocation failures in turn, with sanitizers, then a fuzz round.

set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
shared="$root/PrivateFrameworks/SkyLight/src/shared"
client="$root/PrivateFrameworks/SkyLight/src/client"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

inc=(-I "$shared" -I "$client" -I "$here")
sources=("$here/check.c" "$client/ws_client.c" "$shared/ws_wire.c")
warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

have_gcc14=0
if command -v gcc-14 >/dev/null 2>&1; then
	have_gcc14=1
fi

# The alloc-failure loop needs --wrap=malloc, a clang linker feature; the gcc build runs
# everything else.
clang "${warn[@]}" "${san[@]}" "${inc[@]}" \
	-Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free \
	-o "$out/check-clang" "${sources[@]}"
if [ "$have_gcc14" -eq 1 ]; then
	gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "${sources[@]}"
else
	echo "skylight_client: PARTIAL SKIP gcc-14: not installed"
fi

fuzz_sources=("$here/fuzz.c" "$client/ws_client.c" "$shared/ws_wire.c")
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
