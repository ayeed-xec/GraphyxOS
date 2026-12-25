#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds Tools/iig, the interface generator for the .iig dialect (ADR-61).
# It is C++17 linked to libclang's C API; the clang-c headers are vendored in
# include/clang-c because a host clang ships libclang without them. The library
# is the toolchain LLVM's when that install exists, otherwise the Mac's own:
# Xcode's or the Command Line Tools'. On Linux it is the one beside clang++:
# the stage-1 LLVM installs lib/libclang.so next to its bin/.
#
#   Tools/iig/build.sh [--out <path>]
#
# The default output is build/host/bin/iig, the same place the other stage-1
# host tools land; --out is for a scratch build in .scratch/.

set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
TREE=$(cd "$HERE/../.." && pwd)
OUT=$TREE/build/host/bin/iig

while [[ $# -gt 0 ]]; do
	case $1 in
	--out)
		OUT=$2
		shift 2
		;;
	*)
		echo "build.sh: unknown argument $1" >&2
		exit 2
		;;
	esac
done

CXX=${CXX:-clang++}
cxx_path=$(command -v "$CXX") || {
	echo "build.sh: no $CXX on PATH" >&2
	exit 1
}

# libclang: pick the first install that has both the dylib and a matching
# clang-c/Index.h. The toolchain LLVM is the intended one (Tools/toolchain/llvm);
# a developer Mac without it uses the SDK clang's.
LIBDIR=
for candidate in \
	"$TREE/build/toolchain/llvm/lib" \
	"$(xcode-select -p 2>/dev/null)/Toolchains/XcodeDefault.xctoolchain/usr/lib" \
	/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib \
	/Library/Developer/CommandLineTools/usr/lib; do
	if [[ -n $candidate && -f $candidate/libclang.dylib ]]; then
		LIBDIR=$candidate
		break
	fi
done
if [[ -z $LIBDIR ]]; then
	for candidate in "$(dirname "$cxx_path")/../lib" /usr/lib /usr/local/opt/llvm/lib /opt/homebrew/opt/llvm/lib; do
		if [[ -f $candidate/libclang.so || -f $candidate/libclang.dylib ]]; then
			LIBDIR=$candidate
			break
		fi
	done
fi
if [[ -z $LIBDIR ]]; then
	echo "build.sh: no libclang found; build the toolchain LLVM or install the Command Line Tools" >&2
	exit 1
fi
LIBDIR=$(cd "$LIBDIR" && pwd)

# Off Darwin libclang comes from the same install as the compiler above.
resource_flags=()
if [[ $(uname -s) != Darwin ]]; then
	resource_flags=("-DIIG_RESOURCE_DIR=\"$("$CXX" -print-resource-dir)\"")
fi

mkdir -p "$(dirname "$OUT")"
"$CXX" -std=c++17 -O2 -Wall -Wextra -Werror \
	-I"$HERE/include" ${resource_flags[@]+"${resource_flags[@]}"} \
	"$HERE/src/main.cc" \
	"$HERE/src/parse.cc" \
	"$HERE/src/emit.cc" \
	-L"$LIBDIR" -lclang \
	-Wl,-rpath,"$LIBDIR" \
	-o "$OUT"

echo "iig: built $OUT (libclang: $LIBDIR)"
