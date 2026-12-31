#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The arm64 backends (Kernel/libcc_kext/src/arch/arm64) against the portable
# oracles in the same tree, cross-compiled and run under qemu. There is no arm64
# hardware here, so a pass is a pass on qemu's model of the crypto extensions.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_arm64.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
cc=${CC_AARCH64:-aarch64-linux-gnu-gcc}
qemu=${QEMU_AARCH64:-qemu-aarch64}
# Not plain max: QEMU 8.2.10 with 2048-bit SVE gives wrong AES from the portable
# code, at some addresses only. Nothing here uses SVE.
qemu_cpu=max,sve=off,sme=off
static=-static
if ! command -v "$cc" >/dev/null 2>&1 || ! command -v "$qemu" >/dev/null 2>&1; then
	if [ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ]; then
		# No Linux cross toolchain: this host has the arm64 hardware, so build
		# the same check with the host compiler and run it natively.
		cc=clang
		qemu=
		static=
	else
		echo "libcc_kext_arm64: need $cc and $qemu, or an arm64 Darwin host" >&2
		exit 1
	fi
fi

"$cc" -std=gnu11 -O2 $static -Wall -Wextra -Werror -Wshadow -Wconversion \
	-march=armv8-a+crypto+sha2+sha3 \
	-I"$library/include" -I"$library/src/modes" \
	-o "$dir/check" \
	"$library/src/arch/arm64/aes_armv8.c" \
	"$library/src/arch/arm64/ghash_pmull.c" \
	"$library/src/arch/arm64/sha1_ce.c" \
	"$library/src/arch/arm64/sha256_ce.c" \
	"$library/src/arch/arm64/sha512_ce.c" \
	"$library/src/modes/aes_core.c" \
	"$library/src/modes/aes_dispatch.c" \
	"$library/src/modes/ghash.c" \
	"$library/src/cpu/probe.c" \
	"$library/src/digest/sha1.c" \
	"$library/src/digest/sha2.c" \
	"$library/src/digest/ccdigest.c" \
	"$library/src/misc/cc_misc.c" \
	"$root/Tests/host/libcc_kext_arm64/check.c"

if [ -n "$qemu" ]; then
	"$qemu" -cpu "$qemu_cpu" "$dir/check"
else
	"$dir/check"
fi
