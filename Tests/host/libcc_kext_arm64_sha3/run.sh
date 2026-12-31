#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Keccak-f[1600] on the ARMv8.2 SHA-3 instructions against a reference written
# from FIPS 202, cross-compiled with +sha3 and run under qemu. There is no
# arm64 hardware here, so a pass is a pass on qemu's model of EOR3/RAX1/XAR.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_arm64_sha3.XXXXXX")}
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
		echo "libcc_kext_arm64_sha3: need $cc and $qemu, or an arm64 Darwin host" >&2
		exit 1
	fi
fi

units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/digest" -name '*.c' | sort)
"$cc" -std=gnu11 -O2 $static -Wall -Wextra -Werror -Wshadow -Wconversion \
	-march=armv8.2-a+sha3 \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" \
	"$library/src/arch/arm64/sha1_ce.c" \
	"$library/src/arch/arm64/sha256_ce.c" \
	"$library/src/arch/arm64/sha512_ce.c" \
	"$library/src/arch/arm64/sha3_armv8.c" \
	"$library/src/cpu/probe.c" \
	"$library/src/misc/cc_misc.c" \
	"$root/Tests/host/libcc_kext_arm64_sha3/check.c"

if [ -n "$qemu" ]; then
	"$qemu" -cpu "$qemu_cpu" "$dir/check"
else
	"$dir/check"
fi

# The extension must actually be emitted, or the suite proves nothing. The
# compiler writes the assembly itself, so no disassembler (and no GPL tool) is
# needed: the same unit, the same flags.
"$cc" -std=gnu11 -O2 -S -march=armv8.2-a+sha3 \
	-I"$library/include" \
	-o "$dir/sha3_armv8.s" \
	"$library/src/arch/arm64/sha3_armv8.c"
if ! grep -qE '(^|[[:space:]])(eor3|rax1|xar)[.[:space:]]' "$dir/sha3_armv8.s"; then
	echo "libcc_kext_arm64_sha3: no EOR3/RAX1/XAR in the assembly" >&2
	exit 1
fi
echo "instruction check: EOR3/RAX1/XAR present"
