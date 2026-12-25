#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the UI runtime and its check on the build host with clang, runs it, and
# leaves the rendered frames in .scratch/ui-runtime/<run>/frames. forge builds the
# same sources for x86_64-graphyx and arm64-graphyx once a target sysroot exists;
# this script is what CI runs today because the host toolchain needs no sysroot.
#
# The seam that makes that port possible is enforced here: the framework sources
# compile with -nostdinc and may include only their own public headers, the
# libSystem header set (S13) and the compiler's freestanding headers. A framework
# that reaches for stdio fails this build instead of failing on GRAPHYX later.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
run="$root/.scratch/ui-runtime/$(date +%Y%m%d-%H%M%S)"
mkdir -p "$run/frames"

cc=${CC:-clang}
cflags="-std=c11 -O1 -g -Wall -Wextra -Werror"
sysinc="-I$root/Libraries/libSystem/include -I$root/Frameworks/CoreFoundation/include -I$root/Frameworks/CoreGraphics/include -I$root/Frameworks/CoreText/include -I$root/Frameworks/AppKit/include -I$root/Frameworks/Foundation/include -isystem $($cc -print-resource-dir)/include -nostdinc"

# Only these headers may appear in a framework source or public header: the
# libSystem seam, a public header of one of our own frameworks, a compiler
# freestanding header, or objc/objc.h and objc/message.h -- the Objective-C
# runtime's own two headers (objc4's), which the AppKit object model includes.
# The framework names are spelled out so a new framework has to be added here
# (and to the include paths above) on purpose.
allowed='System/system\.h|CoreFoundation/[A-Za-z]+\.h|CoreGraphics/[A-Za-z]+\.h|CoreText/[A-Za-z]+\.h|AppKit/[A-Za-z]+\.h|Foundation/[A-Za-z]+\.h|objc/objc\.h|objc/message\.h|stddef\.h|stdint\.h|stdbool\.h|stdarg\.h'
bad=""
seen="|"
while IFS= read -r line; do
	name=${line#\#include <}
	name=${name%>}
	case "$seen" in *"|$name|"*) continue ;; esac
	if [[ $name =~ ^($allowed)$ ]]; then
		continue
	fi
	seen+="$name|"
	bad+="$name"$'\n'
done < <(grep -rhoE '^#include <[^>]+>' \
	"$root"/Frameworks/*/src "$root"/Frameworks/*/include)
if [ -n "$bad" ]; then
	echo "framework sources include headers outside the S13 seam:" >&2
	echo "$bad" >&2
	exit 1
fi

# Frameworks compile against the seam: -nostdinc, only System/surface.h and the
# compiler's freestanding headers. The app compiles normally (an app may use stdio;
# a framework may not).
objdir="$run/obj"
mkdir -p "$objdir"
for src in "$root"/Frameworks/*/src/*.c; do
	$cc $cflags $sysinc -c "$src" -o "$objdir/$(basename "$src" .c).o"
done

$cc $cflags \
	-I"$root/Libraries/libSystem/include" \
	-I"$root/Frameworks/CoreFoundation/include" \
	-I"$root/Frameworks/CoreGraphics/include" \
	-I"$root/Frameworks/CoreText/include" \
	-I"$root/Frameworks/AppKit/include" \
	-I"$root/Frameworks/Foundation/include" \
	"$here"/main.c "$objdir"/*.o \
	-o "$run/ui-runtime" -lm

"$run/ui-runtime" "$run/frames"

echo "frames: $run/frames"
