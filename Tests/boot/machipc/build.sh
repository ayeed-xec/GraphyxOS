#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build machipc, the x86_64 program Tests/boot/smoke-machipc.sh boots:
#
#   build.sh <output file>
#
# It links like T0 (Tests/boot/t0/run.sh says why that takes Apple's ld64) and
# shares T0's entry point. There is no arm64 build: a RELEASE
# kernel starts no static arm64 program.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
out=${1:?usage: build.sh <output file>}
mkdir -p "$(dirname "$out")"

compiler=${STAGE1_CC:-$(command -v clang)}
linker=${APPLE_LD64:-}
if [ -z "$linker" ]; then
	tools=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin 2>/dev/null) || tools=""
	linker=${tools:+$tools/ld64}
fi
if [ -z "$linker" ] || [ ! -x "$linker" ]; then
	echo "machipc: no ld64: build it with Tools/toolchain/ld64.sh, or set APPLE_LD64" >&2
	exit 1
fi
read -r version <"$root/Tools/forge/deployment-version"

"$compiler" --target="x86_64-graphyx-macosx$version" -static -nostdlib -ffreestanding \
	-fno-stack-protector -std=gnu11 -Wall -Wextra -Werror -Wshadow \
	-I"$root/Tests/host/libxpc_behaviour/include" \
	--ld-path="$linker" -Wl,-Z -Wl,-e,_start \
	-o "$out" "$root/Tests/boot/t0/start.S" "$here/traps.S" "$here/machipc.c"
echo "machipc: built $out"
