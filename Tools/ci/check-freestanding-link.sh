#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The kernel archive link gate. Every unit of Kernel/libcc_kext is compiled
# freestanding, with no host header on the include path, then linked with
# `ld -r` as the kernel archive is. Any undefined symbol outside
# Tools/ci/freestanding-symbols.txt fails the gate: that is where a libgcc
# helper (__udivti3), a libc call, or a __builtin_cpu_supports dispatch table
# (__cpu_model, __cpu_indicator_init) would otherwise reach a kext and fail at
# load time, or worse, call into a constructor the kernel never ran.
#
# The two headers under Tools/ci/freestanding/include/ model what a kernel
# target sees instead of a hosted <string.h>/<stdlib.h>; they declare, they do
# not implement, and a call to anything they declare is caught above.
#
# The archive must also export none of the names XNU defines itself in
# Tools/ci/xnu-corecrypto-symbols.txt; a global definition that collides with
# one of XNU's strong definitions fails the link with duplicate symbols.
#
# Environment: CC (default clang), LD (default ld), BUILD_DIR (a fresh
# directory; the run never writes outside it).
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
cc=${CC:-clang}
ld=${LD:-ld}
library=$root/Kernel/libcc_kext
shim=$root/Tools/ci/freestanding/include
allow=$root/Tools/ci/freestanding-symbols.txt
xnu_symbols=$root/Tools/ci/xnu-corecrypto-symbols.txt

if ! command -v "$cc" >/dev/null 2>&1; then
	echo "error: $cc is required for the freestanding link gate." >&2
	exit 1
fi
if ! command -v "$ld" >/dev/null 2>&1; then
	echo "error: $ld is required for the freestanding link gate." >&2
	exit 1
fi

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

dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_freestanding.XXXXXX")}
mkdir -p "$dir/obj"

units=$(find "$library/src" -name '*.c' | LC_ALL=C sort)
count=0
for unit in $units; do
	obj=$dir/obj/$(printf '%s' "${unit#"$library/"}" | tr '/' '_').o
	if ! "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-ffreestanding -nostdinc -DKERNEL -D__KERNEL__ \
		-fno-pic -fno-pie -fno-stack-protector \
		-isystem "$res" -isystem "$shim" -I "$library/include" \
		-c "$unit" -o "$obj"; then
		echo "error: $unit does not compile freestanding" >&2
		exit 1
	fi
	count=$((count + 1))
done

"$ld" -r -o "$dir/libcc_kext.o" "$dir"/obj/*.o

# Sort both sides so the diff is readable. An allowlist entry may be a symbol
# the current code does not use yet; only unexpected symbols fail the gate.
actual=$dir/undefined.txt
expected=$dir/allow.txt
nm -u "$dir/libcc_kext.o" | awk 'NF { s = $NF; sub(/^_/, "", s); print s }' | LC_ALL=C sort -u >"$actual"
sed -e 's/#.*//' "$allow" | awk 'NF { s = $1; sub(/^_/, "", s); print s }' | LC_ALL=C sort -u >"$expected"

unexpected=$(LC_ALL=C comm -23 "$actual" "$expected")
if [ -n "$unexpected" ]; then
	echo "check-freestanding-link: undefined symbols not in $(basename "$allow"):" >&2
	for sym in $unexpected; do
		echo "  $sym" >&2
		for obj in "$dir"/obj/*.o; do
			if nm -u "$obj" 2>/dev/null | awk 'NF { s = $NF; sub(/^_/, "", s); print s }' | grep -x "$sym" >/dev/null; then
				echo "    from ${obj#"$dir"/obj/}" >&2
			fi
		done
	done
	exit 1
fi

# A kernel archive definition with one of XNU's own names is a duplicate at
# link time; report each offending name and the object that defines it.
if [ ! -f "$xnu_symbols" ]; then
	echo "error: $xnu_symbols is required for the freestanding link gate." >&2
	exit 1
fi
defined=$dir/defined.txt
forbidden=$dir/xnu-symbols.txt
nm --defined-only -g "$dir/libcc_kext.o" | awk 'NF { s = $NF; sub(/^_/, "", s); print s }' | LC_ALL=C sort -u >"$defined"
sed -e 's/#.*//' "$xnu_symbols" | awk 'NF { s = $1; sub(/^_/, "", s); print s }' | LC_ALL=C sort -u >"$forbidden"
collisions=$(LC_ALL=C comm -12 "$defined" "$forbidden")
if [ -n "$collisions" ]; then
	echo "check-freestanding-link: archive exports names XNU defines:" >&2
	for sym in $collisions; do
		echo "  $sym" >&2
		for obj in "$dir"/obj/*.o; do
			if nm --defined-only -g "$obj" 2>/dev/null | awk 'NF { s = $NF; sub(/^_/, "", s); print s }' | grep -x "$sym" >/dev/null; then
				echo "    defined in ${obj#"$dir"/obj/}" >&2
			fi
		done
	done
	exit 1
fi

echo "check-freestanding-link: $count units, ld -r ok, $(wc -l <"$actual" | tr -d ' ') undefined symbols allowed"
