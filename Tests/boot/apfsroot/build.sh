#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build what Tests/boot/smoke-apfs.sh boots, in two steps, since the program is
# signed between them:
#
#   build.sh program <x86_64|arm64> <output file>
#   build.sh image <signed program> <mkapfs> <output image> [mkapfs option]...
#
# The program links like T0 (Tests/boot/t0/run.sh says why that takes Apple's
# ld64) and shares T0's entry point. In the image it is /sbin/launchd.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
usage() {
	echo "usage: build.sh program <arch> <output> | image <program> <mkapfs> <output> [option]..." >&2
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
		echo "apfsroot: no ld64: build it with Tools/toolchain/ld64.sh, or set APPLE_LD64" >&2
		exit 1
	fi
	read -r version <"$root/Tools/forge/deployment-version"
	"$compiler" --target="$arch-graphyx-macosx$version" -static -nostdlib -ffreestanding \
		-fno-stack-protector -std=gnu11 -Wall -Wextra -Werror -Wshadow \
		--ld-path="$linker" -Wl,-Z -Wl,-e,_start \
		-o "$out" "$root/Tests/boot/t0/start.S" "$here/traps.S" "$here/apfsroot.c"
	echo "apfsroot: built $out"
elif [ "$what" = image ]; then
	program=$1
	mkapfs=$2
	out=$3
	shift 3
	[ -n "$out" ] || usage
	mkdir -p "$(dirname "$out")"
	work=$(mktemp -d "${TMPDIR:-/tmp}/apfsroot.XXXXXX")
	clang -std=gnu17 -O1 -Wall -Wextra -Werror -o "$work/make-tree" "$here/tree.c"
	mkdir -p "$work/root/sbin"
	"$work/make-tree" "$work/root"
	cp "$program" "$work/root/sbin/launchd"
	chmod 755 "$work/root/sbin/launchd"
	"$mkapfs" "$@" "$work/root" "$out"
	echo "apfsroot: wrote $out"
else
	usage
fi
