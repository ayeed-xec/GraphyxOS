#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build what Tests/boot/smoke-apfs-write.sh boots, in two steps, since the program is
# signed between them:
#
#   build.sh program <x86_64|arm64> <output file>
#   build.sh image <signed program> <mkapfs> <output image>
#
# The program links like T0 (Tests/boot/t0/run.sh says why that takes Apple's
# ld64) and shares T0's entry point. In the image, the root, it is /sbin/launchd.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
usage() {
	echo "usage: build.sh program <arch> <output> | image <program> <mkapfs> <output>" >&2
	exit 2
}

[ "$#" -ge 3 ] || usage
what=$1
shift
if [ "$what" = program ]; then
	arch=$1
	out=$2
	mkdir -p "$(dirname "$out")"
	compiler=${STAGE1_CC:-$(command -v clang)}
	linker=${APPLE_LD64:-}
	if [ -z "$linker" ]; then
		tools=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin 2>/dev/null) || tools=""
		linker=${tools:+$tools/ld64}
	fi
	if [ -z "$linker" ] || [ ! -x "$linker" ]; then
		echo "apfswrite: no ld64: build it with Tools/toolchain/ld64.sh, or set APPLE_LD64" >&2
		exit 1
	fi
	read -r version <"$root/Tools/forge/deployment-version"
	"$compiler" --target="$arch-graphyx-macosx$version" -static -nostdlib -ffreestanding -O2 \
		-fno-builtin -fno-stack-protector -std=gnu11 -Wall -Wextra -Werror -Wshadow \
		--ld-path="$linker" -Wl,-Z -Wl,-e,_start \
		-o "$out" "$root/Tests/boot/t0/start.S" "$root/Tests/boot/apfsroot/traps.S" "$here/apfswrite.c"
	echo "apfswrite: built $out"
elif [ "$what" = image ] && [ "$#" -eq 3 ]; then
	work=$(mktemp -d "${TMPDIR:-/tmp}/apfswrite.XXXXXX")
	mkdir -p "$(dirname "$3")" "$work/root/sbin" "$work/root/dev" "$work/root/mnt"
	cp "$1" "$work/root/sbin/launchd"
	chmod 755 "$work/root/sbin/launchd"
	# Lines of 16 bytes that count, for check_packed().
	printf 'packed %08d\n' $(seq 0 131071) >"$work/root/packed"
	"$2" -s 64 -z "$work/root" "$3"
	echo "apfswrite: wrote $3"
else
	usage
fi
