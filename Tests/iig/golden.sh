#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WP1.9: the generated output is checked in and byte-compared, so a change to
# Tools/iig that alters a header is a visible diff rather than a silent one.
# Every one of the inputs is generated twice, into separate directories, and
# the two runs must agree with each other and with Tests/iig/golden/.
#
#   Tests/iig/golden.sh            compare
#   Tests/iig/golden.sh --update   rewrite the checked-in copies
#
# The checked-in copies are clang-formatted output: the tool emits the SPDX
# header and readable code, and both this script and Tests/iig/golden/ run it
# through the repository's .clang-format, so the goldens pass the format gate
# like any other header we own (Tools/ci/check-format.sh). Determinism is
# compared on the raw bytes, before formatting.
#
# The tool must be built first (Tools/iig/build.sh); IIG= names another binary.
set -euo pipefail

tree=$(cd "$(dirname "$0")/../.." && pwd)
iig=${IIG:-$tree/build/host/bin/iig}
update=no
if [ "${1:-}" = "--update" ]; then
	update=yes
fi
if [ ! -x "$iig" ]; then
	echo "golden.sh: no iig at $iig (run Tools/iig/build.sh, or set IIG)" >&2
	exit 1
fi
if ! command -v clang-format >/dev/null 2>&1; then
	echo "golden.sh: clang-format is required to format the goldens" >&2
	exit 1
fi

# xcrun answers on a Mac; forge answers the same query from its own sysroot,
# where the target has to be named too. The output is the same either way.
if [ -n "${FORGE:-}" ]; then
	sdk=$("$FORGE" sdk -t x86_64-graphyx --show-sdk-path)
else
	sdk=$(xcrun --show-sdk-path)
fi
flags=(--target=x86_64-graphyx-macosx
       -I "$tree/Kernel/xnu/iokit" -I "$tree/Kernel/xnu/osfmk" -I "$tree/Kernel/xnu/bsd"
       -I "$tree/Kernel/xnu/EXTERNAL_HEADERS" -isysroot "$sdk" -xc++ -std=gnu++2b
       -D__IIG=1 -DDRIVERKIT_PRIVATE=1)

scratch=$(mktemp -d "${TMPDIR:-/tmp}/iig-golden.XXXXXX")
trap 'rm -rf "$scratch"' EXIT

generate() {  # $1 = output root
	local out=$1
	mkdir -p "$out/DriverKit" "$out/Tests/TestServices"
	local f stem
	for f in "$tree"/Kernel/xnu/iokit/DriverKit/*.iig; do
		stem=$(basename "$f" .iig)
		"$iig" --def "$f" --header "$out/DriverKit/$stem.h" \
		       --impl "$out/DriverKit/$stem.iig.cpp" --framework-name DriverKit -- \
		       "${flags[@]}"
	done
	"$iig" --def "$tree/Kernel/xnu/iokit/Tests/TestServices/TestDextRematch.iig" \
	       --header "$out/Tests/TestServices/TestDextRematch.h" \
	       --impl "$out/Tests/TestServices/TestDextRematch.iig.cpp" \
	       --framework-name DriverKit -- "${flags[@]}" \
	       -I "$tree/Kernel/xnu/iokit/Tests/TestServices"
	# A class of a kext, which its own header declares (ADR-622).
	mkdir -p "$out/family"
	"$iig" --def "$tree/Tests/iig/family/TestFamilyDevice.iig" \
	       --header "$out/family/TestFamilyDevice.h" \
	       --impl "$out/family/TestFamilyDevice.iig.cpp" \
	       --framework-name TestDriverKit -- "${flags[@]}"
	# Two classes of Apple's families. Their LOCALONLY methods are the driver's
	# half (PCIDriverKit/IOPCIDevice.cpp defines them with DriverKit's types), so
	# the kernel class gets neither a declaration nor a body for them.
	mkdir -p "$out/PCIDriverKit" "$out/BlockStorageDeviceDriverKit"
	"$iig" --def "$tree/Kernel/Extensions/IOPCIFamily/PCIDriverKit/IOPCIDevice.iig" \
	       --header "$out/PCIDriverKit/IOPCIDevice.h" \
	       --impl "$out/PCIDriverKit/IOPCIDevice.iig.cpp" \
	       --framework-name PCIDriverKit -- "${flags[@]}"
	"$iig" --def "$tree/Kernel/Extensions/IOStorageFamily/BlockStorageDeviceDriverKit/IOUserBlockStorageDevice.iig" \
	       --header "$out/BlockStorageDeviceDriverKit/IOUserBlockStorageDevice.h" \
	       --impl "$out/BlockStorageDeviceDriverKit/IOUserBlockStorageDevice.iig.cpp" \
	       --framework-name BlockStorageDeviceDriverKit -- "${flags[@]}"
}

generate "$scratch/one"
generate "$scratch/two"

# A class that EXTENDS another adds its messages to it, and TYPE() finds them there.
mkdir -p "$scratch/extended"
{
	while IFS= read -r line; do
		printf '%s\n' "$line"
	done <"$tree/Tests/iig/family/TestFamilyDevice.iig"
	printf '%s\n' 'class EXTENDS (TestFamilyDevice) TestFamilyDevicePrivate' '{' \
		'	virtual void Ready(OSAction * action TARGET) LOCAL;' \
		'	virtual void _Ready(OSAction * action) LOCAL TYPE(Ready);' '};'
} >"$scratch/extended/TestFamilyDevice.iig"
"$iig" --def "$scratch/extended/TestFamilyDevice.iig" --header "$scratch/extended/out.h" \
	--impl "$scratch/extended/out.cpp" --framework-name TestDriverKit -- "${flags[@]}"

# A TYPE() with a wrong name is refused, in its own class and in another.
mkdir -p "$scratch/wrong"
for target in TestFamilyDevice::Completed Completed Nothing::CompleteReport IOService::Nothing; do
	wrong="$scratch/wrong/${target//:/_}.iig"
	while IFS= read -r line; do
		printf '%s\n' "${line/TYPE(TestFamilyDevice::CompleteReport)/TYPE($target)}"
	done <"$tree/Tests/iig/family/TestFamilyDevice.iig" >"$wrong"
	if "$iig" --def "$wrong" --header "$scratch/wrong/out.h" --impl "$scratch/wrong/out.cpp" \
		--framework-name TestDriverKit -- "${flags[@]}" 2>"$scratch/wrong/log"; then
		echo "golden.sh: TYPE($target) was accepted" >&2
		exit 1
	fi
	if ! grep -qF "TYPE($target) names no message" "$scratch/wrong/log"; then
		cat "$scratch/wrong/log" >&2
		exit 1
	fi
done

# Determinism: two runs, byte-identical.
if ! diff -r "$scratch/one" "$scratch/two" >/dev/null; then
	echo "golden.sh: two runs disagree" >&2
	diff -r "$scratch/one" "$scratch/two" | head -20 >&2
	exit 1
fi

# A LOCALONLY method of a family's class is not the kernel's: no declaration
# in the class, no body. One of xnu's own classes still has both.
for name in 'IOPCIDevice::MemoryRead32' 'IOPCIDevice::Open' 'IOUserBlockStorageDevice::DoAsyncUnmapPriv'; do
	if grep -rqF "$name(" "$scratch/one/PCIDriverKit" "$scratch/one/BlockStorageDeviceDriverKit"; then
		echo "golden.sh: the kernel got a body for $name" >&2
		exit 1
	fi
done
# The driver's class in the same header declares them; the kernel's methods
# are the lines of a macro, which end in a backslash.
for decl in 'virtual void MemoryRead32\(' 'virtual kern_return_t DoAsyncUnmapPriv\('; do
	if grep -rqE "$decl.*\\\\\$" "$scratch/one/PCIDriverKit" "$scratch/one/BlockStorageDeviceDriverKit"; then
		echo "golden.sh: the kernel class declares $decl" >&2
		exit 1
	fi
	if ! grep -rqE "$decl" "$scratch/one/PCIDriverKit" "$scratch/one/BlockStorageDeviceDriverKit"; then
		echo "golden.sh: the driver's class lost $decl" >&2
		exit 1
	fi
done

count=$(find "$scratch/one" -name '*.h' -o -name '*.iig.cpp' | wc -l | tr -d ' ')

# The checked-in copies are formatted: the same .clang-format the gate resolves,
# named explicitly because the scratch tree is outside the repository.
find "$scratch/one" -name '*.h' -o -name '*.iig.cpp' | while read -r f; do
	clang-format -i --style="file:$tree/.clang-format" "$f"
done

if [ "$update" = yes ]; then
	mkdir -p "$tree/Tests/iig/golden/DriverKit" "$tree/Tests/iig/golden/Tests/TestServices"
	cp -R "$scratch/one/." "$tree/Tests/iig/golden/"
	echo "golden.sh: wrote $count files to Tests/iig/golden"
	exit 0
fi

if ! diff -r "$scratch/one" "$tree/Tests/iig/golden" >/dev/null; then
	echo "golden.sh: output differs from Tests/iig/golden" >&2
	diff -r "$scratch/one" "$tree/Tests/iig/golden" | head -40 >&2
	exit 1
fi
echo "golden.sh: $count files, two runs identical, matches Tests/iig/golden"
