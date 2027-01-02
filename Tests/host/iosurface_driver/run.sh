#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# IOSurface.kext (ADR-660) on the host, with iokit.h in place of the kernel: clang and
# gcc-14 with -Werror, address and undefined sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
kext="$(cd "$here/../../.." && pwd)/Kernel/Extensions/IOSurface-kext"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out/include/IOKit" "$out/include/mach"

for name in IOKit/{IOBufferMemoryDescriptor,IOKitKeys,IOLocks,IOService,IOUserClient}.h; do
	[[ -e "$out/include/$name" ]] || echo '#include "iokit.h"' >"$out/include/$name"
done
[[ -e "$out/include/mach/vm_statistics.h" ]] ||
	echo '#define VM_LEDGER_TAG_GRAPHICS 4' >"$out/include/mach/vm_statistics.h"

common=(-g -O1 -Wall -Wextra -Werror -Wshadow "-fsanitize=address,undefined"
	-fno-sanitize-recover=all -I "$kext/src" -I "$kext/include" -I "$here")
for compiler in clang gcc-14; do
	case $compiler in
	clang) cxx=(clang++ -Wno-c99-designator) ;;
	# An object is zeroed before its constructor, as in the kernel.
	*) cxx=(g++-14 -fno-lifetime-dse) ;;
	esac
	if ! command -v "$compiler" >/dev/null 2>&1 || ! command -v "${cxx[0]}" >/dev/null 2>&1; then
		echo "iosurface_driver: $compiler not installed; skipped"
		continue
	fi
	objects=()
	for source in "$kext/src"/surface_{layout,state}.c; do
		objects+=("$out/$compiler-$(basename "$source").o")
		"$compiler" -std=gnu11 "${common[@]}" -c -o "${objects[-1]}" "$source"
	done
	for source in "$kext/src"/IOSurface{,Root,Client}.cpp "$here/check.cpp"; do
		objects+=("$out/$compiler-$(basename "$source").o")
		"${cxx[@]}" -std=gnu++17 "${common[@]}" -isystem "$out/include" \
			-c -o "${objects[-1]}" "$source"
	done
	"${cxx[0]}" -fsanitize=address,undefined -o "$out/check-$compiler" "${objects[@]}"
	"$out/check-$compiler"
done
