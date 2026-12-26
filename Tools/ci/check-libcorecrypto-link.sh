#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The freestanding corecrypto link gate. Manifests/libcorecrypto_static builds
# every unit of Kernel/libcc_kext with -DCCGLUE_FREESTANDING=1 for both Darwin
# targets, and dyld, which links the archive, has nothing behind it: no
# libSystem, no libkern, no libgcc. Every
# symbol the linker would leave undefined is a symbol the real link fails on,
# which is how an arm64 build found `undefined symbol: _bzero` while x86_64
# linked: on arm64 Darwin clang lowers a zero fill of unknown length to bzero
# rather than memset.
#
# So each unit is compiled for arm64 and for x86_64 with the archive's own flags
# (no host header on the include path, -fno-builtin as the build passes it),
# the objects are linked together, and any undefined symbol outside
# Tools/ci/libcorecrypto-symbols.txt fails the gate. That file is empty on
# purpose: the archive supplies every symbol it calls, from
# Kernel/libcc_kext/src/glue/mem_primitives.c and nowhere else. The link
# does not resolve or refuse undefined symbols, so that nm can name every one of
# them and the unit that calls it. ld64.lld has no -r and links a dylib; Apple's
# ld refuses a dylib without libSystem and has -r. Both compute the same closure.
#
# Environment: CC (default clang), LD and NM (default ld and nm on Darwin, and
# the stage-1 ld64.lld and llvm-nm elsewhere: the gate image has no binutils),
# BUILD_DIR (a fresh directory; the run never writes outside it).
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
cc=${CC:-clang}
if [ "$(uname -s)" = Darwin ]; then
	ld=${LD:-ld}
	nm=${NM:-nm}
	link=(-r)
else
	ld=${LD:-ld64.lld}
	nm=${NM:-llvm-nm}
	link=(-dylib -undefined dynamic_lookup)
fi
library=$root/Kernel/libcc_kext
allow=$root/Tools/ci/libcorecrypto-symbols.txt
deployment=$(cat "$root/Tools/forge/deployment-version")

for tool in "$cc" "$ld" "$nm"; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "error: $tool is required for the libcorecrypto link gate." >&2
		exit 1
	fi
done

# The compiler's own headers (stdint.h, stddef.h, ...) are the only ones a
# freestanding build may see. GCC has no -print-resource-dir; ask each form in
# turn and keep the one that really holds stddef.h.
res=$("$cc" -print-resource-dir 2>/dev/null || true)
if [ -n "$res" ] && [ -f "$res/include/stddef.h" ]; then
	res=$res/include
else
	res=$("$cc" -print-file-name=include 2>/dev/null || true)
fi
if [ -z "$res" ] || [ ! -f "$res/stddef.h" ]; then
	echo "error: cannot find the compiler include directory for $cc" >&2
	exit 1
fi

dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcorecrypto_link.XXXXXX")}
units=$(find "$library/src" -name '*.c' | LC_ALL=C sort)

for arch in arm64 x86_64; do
	mkdir -p "$dir/$arch"
	count=0
	for unit in $units; do
		obj=$dir/$arch/$(printf '%s' "${unit#"$library/"}" | tr '/' '_').o
		if ! "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
			--target="$arch-graphyx-macosx$deployment" -ffreestanding -fno-builtin \
			-fblocks -nostdinc -DCCGLUE_FREESTANDING=1 \
			-isystem "$res" -I "$library/include" \
			-c "$unit" -o "$obj"; then
			echo "error: $unit does not compile freestanding for $arch" >&2
			exit 1
		fi
		count=$((count + 1))
	done

	"$ld" "${link[@]}" -arch "$arch" \
		-platform_version macos "$deployment" "$deployment" \
		-o "$dir/libcorecrypto_$arch" "$dir/$arch"/*.o

	# Neither form of nm's undefined report is assumed: the symbol is the last
	# field whether nm prints a bare name or a `U name` line, and an earlier
	# gate that matched only the second form saw nothing at all.
	actual=$dir/undefined_$arch.txt
	expected=$dir/allow_$arch.txt
	"$nm" -u "$dir/libcorecrypto_$arch" | awk 'NF { print $NF }' | LC_ALL=C sort -u >"$actual"
	sed -e 's/#.*//' "$allow" | awk 'NF { print $1 }' | LC_ALL=C sort -u >"$expected"

	unexpected=$(LC_ALL=C comm -23 "$actual" "$expected")
	if [ -n "$unexpected" ]; then
		echo "check-libcorecrypto-link: $arch: undefined symbols not in $(basename "$allow"):" >&2
		for sym in $unexpected; do
			echo "  $sym" >&2
			for obj in "$dir/$arch"/*.o; do
				if "$nm" -u "$obj" 2>/dev/null | awk 'NF { print $NF }' | grep -x "$sym" >/dev/null; then
					echo "    from ${obj##*/}" >&2
				fi
			done
		done
		exit 1
	fi
	echo "check-libcorecrypto-link: $arch: $count units, link ok, $(wc -l <"$actual" | tr -d ' ') undefined symbols"
done
