#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# What iig must refuse: an input that is not there, that is not C++, that uses a type
# nothing declares or names a message no class has, a call without an input or without
# an output, and an output it cannot write. Each is refused with a reason on standard
# error, and no header and no implementation is left behind, whole or in part: the
# kernel build takes a file that is there for one that is good.
set -uo pipefail

tree=$(cd "$(dirname "$0")/../.." && pwd)
iig=${IIG:-$tree/build/host/bin/iig}
if [ ! -x "$iig" ]; then
	echo "refused.sh: no iig at $iig (run Tools/iig/build.sh, or set IIG)" >&2
	exit 1
fi
if [ -n "${FORGE:-}" ]; then
	sdk=$("$FORGE" sdk -t x86_64-graphyx --show-sdk-path)
else
	sdk=$(xcrun --show-sdk-path)
fi
flags=(--target=x86_64-graphyx-macosx
       -I "$tree/Kernel/xnu/iokit" -I "$tree/Kernel/xnu/osfmk" -I "$tree/Kernel/xnu/bsd"
       -I "$tree/Kernel/xnu/EXTERNAL_HEADERS" -isysroot "$sdk" -xc++ -std=gnu++2b
       -D__IIG=1 -DDRIVERKIT_PRIVATE=1)

# BUILD_DIR is also where forge looks for the SDK, so it must name the build, not this test.
base=${BUILD_DIR:-build}
[[ $base = /* ]] || base=$tree/$base
base=$base/host/iig-refused
mkdir -p "$base"
scratch=$(mktemp -d "$base/iig-refused.XXXXXX")
failed=0
cases=0

# refuse <name> <status> <words of the reason> <argument of iig>...
refuse() {
	local name=$1 status=$2 reason=$3 got=0 left
	shift 3
	cases=$((cases + 1))
	mkdir -p "$scratch/$name/out"
	"$iig" "$@" >"$scratch/$name/stdout" 2>"$scratch/$name/stderr" || got=$?
	if [ "$got" -ne "$status" ]; then
		echo "refused.sh: $name: status $got, and not $status" >&2
		failed=1
	fi
	if ! grep -q "iig: error: .*$reason" "$scratch/$name/stderr"; then
		echo "refused.sh: $name: no reason with \"$reason\" on standard error" >&2
		failed=1
	fi
	left=$(find "$scratch/$name/out" -type f | wc -l | tr -d ' ')
	if [ "$left" -ne 0 ] || [ -s "$scratch/$name/stdout" ]; then
		echo "refused.sh: $name: output was left behind" >&2
		failed=1
	fi
}

# input <name> <words of the reason> <input>
input() {
	refuse "$1" 1 "$2" --def "$3" --header "$scratch/$1/out/$1.h" \
		--impl "$scratch/$1/out/$1.iig.cpp" --framework-name TestDriverKit -- "${flags[@]}"
}

family=$tree/Tests/iig/family/TestFamilyDevice.iig
input absent "cannot parse\|clang" "$scratch/absent/NotThere.iig"
input broken "clang: " "$tree/Tests/iig/refused/Broken.iig"
input unknown-type "clang: .*NoSuchType" "$tree/Tests/iig/refused/UnknownType.iig"
input no-message "TYPE(NoMessageDevice::CompleteRepord) names no message" \
	"$tree/Tests/iig/refused/NoMessage.iig"
refuse no-input 2 "--def is required" --header "$scratch/no-input/out/a.h" -- "${flags[@]}"
refuse no-output 2 "nothing to write" --def "$family" --framework-name TestDriverKit -- \
	"${flags[@]}"
refuse no-header-directory 1 "cannot write" --def "$family" \
	--header "$scratch/no-header-directory/out/none/a.h" \
	--impl "$scratch/no-header-directory/out/none/a.iig.cpp" \
	--framework-name TestDriverKit -- "${flags[@]}"

# The same call with places it can write to is taken: the refusals above are about
# the inputs, and not about this script's flags.
mkdir -p "$scratch/good"
if ! "$iig" --def "$family" --header "$scratch/good/a.h" --impl "$scratch/good/a.iig.cpp" \
	--framework-name TestDriverKit -- "${flags[@]}" 2>"$scratch/good/stderr" ||
	[ ! -s "$scratch/good/a.h" ] || [ ! -s "$scratch/good/a.iig.cpp" ]; then
	echo "refused.sh: the good input was not taken" >&2
	failed=1
fi

if [ "$failed" -ne 0 ]; then
	echo "refused.sh: FAILED, see $scratch" >&2
	exit 1
fi
echo "refused.sh: $cases inputs refused, each with its reason and nothing left behind"
