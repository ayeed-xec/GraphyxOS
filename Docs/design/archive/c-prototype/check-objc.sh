#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds and runs the Objective-C object model (G-5) on the build host.
#
# What this proves, and what it does not: the classes in Frameworks/AppKit/src/objc
# compile against the frozen bridge (src/Bridge.h), send real messages, and the
# window, view and control they wrap behave through the C core. It does NOT prove
# the GRAPHYX side: there is no Objective-C runtime in the tree yet -- objc4's
# runtime proper is vendored but never built -- so the host's libobjc stands in
# for it. When the runtime core lands, this script keeps its shape and the
# -lobjc becomes our libobjc4.a; until then the target is the host alone.
#
# Every include is checked against the same list Tests/apps/ui-runtime/run-host.sh
# enforces, because an Objective-C header that reaches for Apple's AppKit would
# pass here and fail on GRAPHYX.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
run="$root/.scratch/objc/$(date +%Y%m%d-%H%M%S)"
mkdir -p "$run/obj" "$run/mobj"

cc=${CC:-clang}
cflags="-std=c11 -O1 -g -Wall -Wextra -Werror"
objcflags="-x objective-c -fobjc-runtime=macosx-10.15 -fno-objc-arc -Wno-objc-root-class"
sysinc="-I$root/Libraries/libSystem/include -I$root/Frameworks/CoreFoundation/include -I$root/Frameworks/CoreGraphics/include -I$root/Frameworks/CoreText/include -I$root/Frameworks/AppKit/include -I$root/Frameworks/Foundation/include -isystem $($cc -print-resource-dir)/include -nostdinc"
# The classes are compiled against the host's objc/ headers (Class, id, SEL,
# BOOL and objc_msgSend are the runtime's, not ours), so -nostdinc is left off
# here. What keeps an Apple header out of AppKit is the include scan below, not
# the search path.
objcsysinc=${sysinc% -nostdinc}

allowed='System/system\.h|CoreFoundation/[A-Za-z]+\.h|CoreGraphics/[A-Za-z]+\.h|CoreText/[A-Za-z]+\.h|AppKit/[A-Za-z]+\.h|Foundation/[A-Za-z]+\.h|stddef\.h|stdint\.h|stdbool\.h|stdarg\.h|objc/[A-Za-z]+\.h'
bad=""
seen="|"
while IFS= read -r line; do
	# grep guarantees the line is "#include <name>" or "#import <name>", so
	# bash's own prefix and suffix strips get the name; no sed, which the
	# host-tool gate bans from build scripts.
	name=${line#*<}
	name=${name%>*}
	case "$seen" in *"|$name|"*) continue ;; esac
	if [[ $name =~ ^($allowed)$ ]]; then
		continue
	fi
	seen+="$name|"
	bad+="$name"$'\n'
done < <(grep -rhoE '^#(include|import) <[^>]+>' "$root"/Frameworks/*/include)
if [ -n "$bad" ]; then
	echo "AppKit public headers include headers outside the seam:" >&2
	echo "$bad" >&2
	exit 1
fi

# The C core: the same objects the UI runtime builds, so the classes are exercised
# against the code that ships rather than against a copy of it.
for src in "$root"/Frameworks/*/src/*.c; do
	$cc $cflags $sysinc -c "$src" -o "$run/obj/$(basename "$src" .c).o"
done

mcount=0
for src in "$root"/Frameworks/AppKit/src/objc/*.m; do
	[ -e "$src" ] || continue
	$cc $objcflags $cflags $objcsysinc -I"$root/Frameworks/AppKit/src" -c \
		"$src" -o "$run/mobj/$(basename "$src" .m).o"
	mcount=$((mcount + 1))
done
if [ "$mcount" -eq 0 ]; then
	echo "error: no Objective-C sources under Frameworks/AppKit/src/objc; the gate would pass having compiled nothing" >&2
	exit 1
fi

# The check's own main, compiled into the class objects. The link itself carries
# no -x: it would apply to every following input, and clang would then read the
# C objects as Objective-C source and lose every symbol they define.
$cc $objcflags $cflags $objcsysinc -I"$root/Frameworks/AppKit/src" -c \
	"$root/Tests/apps/objc-appkit/main.m" -o "$run/mobj/main.o"

# Separate object directories: NSView.c and NSView.m both want NSView.o, and one
# silently replacing the other took the whole C core out of the link.
$cc $cflags "$run/obj"/*.o "$run/mobj"/*.o -o "$run/objc-appkit" -lobjc -lm

"$run/objc-appkit"
echo "objc gate: OK ($mcount classes compiled, behaviour check passed)"
