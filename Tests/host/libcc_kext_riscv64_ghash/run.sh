#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The riscv64 GHASH backend (Kernel/libcc_kext/src/arch/riscv64, Zvbc) against
# the specification's bit-at-a-time fold in src/modes/ghash.c, cross-compiled
# and run under qemu. qemu's `max` CPU is the model that executes Zvbc here;
# there is no riscv64 hardware.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_riscv64_ghash.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
cc=${CC_RISCV64:-riscv64-linux-gnu-gcc}
qemu=${QEMU_RISCV64:-qemu-riscv64}

# A missing cross toolchain or qemu is reported as a skip, with the reason, so
# a machine without them says what it could not check instead of failing over a
# tool it never had. CI sets LIBCC_REQUIRE_TOOLCHAIN=1 and gets a failure.
if ! command -v "$cc" >/dev/null 2>&1 || ! command -v "$qemu" >/dev/null 2>&1; then
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "libcc_kext_riscv64_ghash: $cc or $qemu is not installed" >&2
		exit 1
	fi
	echo "libcc_kext_riscv64_ghash: SKIP: $cc or $qemu is not installed"
	exit 0
fi

"$cc" -std=gnu11 -O2 -static -Wall -Wextra -Werror -Wshadow -Wconversion \
	-march=rv64gcv_zvbc -mabi=lp64d \
	-I"$library/include" -I"$library/src/modes" \
	-o "$dir/check" \
	"$library/src/arch/riscv64/ghash_zvbc.c" \
	"$library/src/modes/ghash.c" \
	"$library/src/cpu/probe.c" \
	"$root/Tests/host/libcc_kext_riscv64_ghash/check.c"

"$qemu" -cpu max "$dir/check"
