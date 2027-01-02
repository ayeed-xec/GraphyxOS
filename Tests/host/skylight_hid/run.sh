#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for ws_hid.c, which is boot keyboard and boot mouse reports and
# repeat timing, for ws_hid_events.c, which is the kernel's event queue and its
# events, and for ws_hid_merge.c, which makes one order of all devices: with address and undefined sanitizers, clang and gcc-14 -Werror,
# and the report fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
inc=(-I "$root/PrivateFrameworks/SkyLight/src/server" -I "$here")
src="$root/PrivateFrameworks/SkyLight/src/server/ws_hid.c"
events="$root/PrivateFrameworks/SkyLight/src/server/ws_hid_events.c"
merge="$root/PrivateFrameworks/SkyLight/src/server/ws_hid_merge.c"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out"

warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
      -Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=(-fsanitize=address,undefined -fno-sanitize-recover=all)

echo "skylight_hid: fuzzing reports"
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    clang "${warn[@]}" "${inc[@]}" -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -o "$out/fuzz-libfuzzer" "$here/fuzz.c" "$src" -lm
    "$out/fuzz-libfuzzer" -max_total_time=3 -max_len=192
else
    clang "${warn[@]}" "${san[@]}" -DWS_HID_FUZZ_STANDALONE "${inc[@]}" -o "$out/fuzz" "$here/fuzz.c" "$src" -lm
    "$out/fuzz"
fi

if ! command -v gcc-14 >/dev/null 2>&1; then
    echo "skylight_hid: PARTIAL SKIP gcc-14: not installed"
fi
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check" "$here/check.c" "$here/events.c" "$here/merge.c" "$src" "$events" "$merge" -lm
"$out/check"
if command -v gcc-14 >/dev/null 2>&1; then
    gcc-14 "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check-gcc" "$here/check.c" "$here/events.c" "$here/merge.c" "$src" "$events" "$merge" -lm
    "$out/check-gcc"
fi
