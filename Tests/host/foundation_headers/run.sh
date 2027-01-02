#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Every public header of Foundation compiles alone: one translation unit for
# each, with nothing of Foundation before the header. A header that leans on what another one
# happened to include first breaks whoever includes it in another order, which
# no build of Foundation itself shows, because its sources all start the same way.
#
# The headers of the system below Foundation are the tree's own; what a build
# generates for them comes from the shim of libcc_kext_security, which compiles
# the same headers for the same reason. BLOCKS_CC names the compiler where clang
# on PATH is another one: it has to know Blocks, Objective-C and macOS.
set -uo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
shim="$root/Tests/host/libcc_kext_security/shim"
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/foundation_headers.XXXXXX")}
mkdir -p "$dir/link/CoreFoundation" "$dir/link/objc" "$dir/unit"

if ! "${BLOCKS_CC:-clang}" -target arm64-graphyx-macosx26.0 -x objective-c -fsyntax-only - \
	</dev/null >/dev/null 2>&1; then
	echo "foundation_headers: SKIP: no compiler here knows Objective-C for macOS (BLOCKS_CC)"
	exit 77
fi

for from in "$shim/CoreFoundation" \
	"$root"/Frameworks/CoreFoundation/Sources/CoreFoundation/{include,internalInclude}; do
	for header in "$from"/*.h; do
		[ -e "$dir/link/CoreFoundation/${header##*/}" ] || ln -s "$header" "$dir/link/CoreFoundation/"
	done
done
for header in "$root"/Libraries/objc4/runtime/*.h; do
	[ -e "$dir/link/objc/${header##*/}" ] || ln -s "$header" "$dir/link/objc/"
done

flags=(-target arm64-graphyx-macosx26.0 -fsyntax-only -fblocks -nostdlibinc -std=gnu11
	-fno-caret-diagnostics -Wno-everything -DDEPLOYMENT_RUNTIME_SWIFT=0
	-include "$here/prefix.h" -I"$shim" -I"$dir/link")
for path in Frameworks/Foundation/include Libraries/libclosure Libraries/libdispatch \
	Libraries/libpthread/include{,/pthread} Libraries/Libc/{include,libdarwin/h} \
	Libraries/TargetConditionals/include Libraries/CarbonHeaders Libraries/libplatform/include \
	Libraries/libmalloc/include Kernel/xnu/{libsyscall/wrappers,bsd,osfmk,iokit} \
	Manifests/Libc/include Kernel/xnu/{EXTERNAL_HEADERS,libkern} Libraries/architecture; do
	flags+=(-isystem "$root/$path")
done

passed=0
failed=0
for header in "$root"/Frameworks/Foundation/include/Foundation/*.h; do
	name=${header##*/}
	for language in objective-c objective-c++; do
		unit="$dir/unit/${name%.h}.$language"
		printf '#import <Foundation/%s>\n' "$name" >"$unit.m"
		standard=(-std=gnu11)
		[ "$language" = objective-c ] || standard=(-std=gnu++17)
		for memory in -fno-objc-arc -fobjc-arc; do
			if "${BLOCKS_CC:-clang}" "${flags[@]}" "${standard[@]}" -x "$language" "$memory" "$unit.m" \
				>"$unit$memory.log" 2>&1; then
				passed=$((passed + 1))
			else
				failed=$((failed + 1))
				echo "FAIL: Foundation/$name alone, as $language with $memory"
				head -n 5 "$unit$memory.log"
			fi
		done
	done
done
echo "foundation_headers: $passed compiled, $failed failed"
[ "$failed" -eq 0 ] || exit 1
# The count grows with every new header, so the line the suite is judged by has none.
echo "foundation_headers: every header compiles alone"
