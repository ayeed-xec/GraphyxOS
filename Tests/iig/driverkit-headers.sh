#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WP1.9: the DriverKit headers this host tool generates are what the kext build
# compiles, so every one of them must compile on its own in kernel mode, and
# every generated .iig.cpp must compile as a kernel unit.
#
# Kernel mode is compiled against the exported header tree a kernel build
# produces (EXPORT_HDRS), because osfmk's libsa string.h and the rest of the
# kernel's include surface only exist there. Point KERNEL_EXPORT_HDRS at one, or
# build the kernel first so build/<arch>-graphyx/xnu/EXPORT_HDRS appears.
#
# The last check is that the description table the emitter writes for OSObject
# mirrors XNU's OSClassDescription field for field.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/iig.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
OUT=$WORK/include
mkdir -p "$OUT/DriverKit" "$OUT/Tests/TestServices" "$WORK/bin"

bash "$ROOT/Tools/iig/build.sh" --out "$WORK/bin/iig" >/dev/null

export_hdrs=${KERNEL_EXPORT_HDRS:-}
if [[ -z $export_hdrs ]]; then
	for candidate in "$ROOT"/build/*-graphyx/xnu/obj/EXPORT_HDRS "$ROOT"/build/*-graphyx/xnu/EXPORT_HDRS; do
		if [[ -d $candidate/iokit ]]; then
			export_hdrs=$candidate
			break
		fi
	done
fi
if [[ -z $export_hdrs ]]; then
	echo "iig: no exported kernel headers (set KERNEL_EXPORT_HDRS or build the kernel first)" >&2
	exit 1
fi
arch=x86_64
case "$export_hdrs" in
*arm64*) arch=arm64 ;;
esac

# xcrun answers on a Mac; forge answers the same query from its own sysroot.
if [[ -n ${FORGE:-} ]]; then
	sdk=$("$FORGE" sdk -t "$arch-graphyx" --show-sdk-path)
else
	sdk=$(xcrun --show-sdk-path)
fi
gen_flags=("--target=$arch-graphyx-macosx" -I "$ROOT/Kernel/xnu/iokit" -I "$ROOT/Kernel/xnu/osfmk" -I "$ROOT/Kernel/xnu/bsd"
	-I "$ROOT/Kernel/xnu/EXTERNAL_HEADERS" -I "$export_hdrs/bsd" -I "$export_hdrs/../bsd" -isysroot "$sdk" -xc++ -std=gnu++2b
	-D__IIG=1 -DDRIVERKIT_PRIVATE=1)

generate() {  # $1 = .iig file, $2 = output header, $3 = output impl
	"$WORK/bin/iig" --def "$1" --header "$2" --impl "$3" --framework-name DriverKit \
		-- "${gen_flags[@]}" ${4:+-I "$4"}
}

count=0
for f in "$ROOT"/Kernel/xnu/iokit/DriverKit/*.iig; do
	stem=$(basename "$f" .iig)
	generate "$f" "$OUT/DriverKit/$stem.h" "$OUT/DriverKit/$stem.iig.cpp"
	count=$((count + 1))
done
if [[ $count -lt 18 ]]; then
	echo "iig: only $count headers were generated" >&2
	exit 1
fi
generate "$ROOT/Kernel/xnu/iokit/Tests/TestServices/TestDextRematch.iig" \
	"$OUT/Tests/TestServices/TestDextRematch.h" \
	"$OUT/Tests/TestServices/TestDextRematch.iig.cpp" \
	"$ROOT/Kernel/xnu/iokit/Tests/TestServices"

machine_flags=()
case "$arch" in
arm64*) machine_flags=(-DVMAPPLE) ;;
esac
kernel_flags=(-std=gnu++2b -fsyntax-only -nostdlibinc -fapple-kext "--target=$arch-graphyx-macosx"
	-isysroot "$sdk" -w -D__IIG=1 -DKERNEL -DKERNEL_PRIVATE -DXNU_KERNEL_PRIVATE
	-DPRIVATE -DRELEASE -DIOKIT -DLIBKERNCPP -DAPPLE -DXNU_TARGET_OS_OSX
	-DXNU_PLATFORM_MacOSX ${machine_flags[@]+"${machine_flags[@]}"} -I "$OUT" -I "$export_hdrs/iokit"
	-I "$export_hdrs/osfmk" -I "$export_hdrs/bsd" -I "$export_hdrs/libkern"
	-I "$export_hdrs/pexpert" -I "$export_hdrs/security"
	-I "$ROOT/Kernel/xnu/EXTERNAL_HEADERS")

for header in "$OUT"/DriverKit/*.h; do
	clang++ -xc++-header "${kernel_flags[@]}" "$header"
done
for unit in "$OUT"/DriverKit/*.iig.cpp; do
	clang++ -xc++ "${kernel_flags[@]}" "$unit"
done

# The description tables must be XNU's OSClassDescription, not a private copy:
# every field the kernel declares has to appear, in declaration order, in the
# table the emitter writes for OSObject. No aws or sed: the host-tool gate
# refuses both (Tools/ci/check-host-tools.sh), so this parses in bash.
struct_fields() {
	local line name inside=0 member_re='^[^;]*[[:space:]]([A-Za-z_][A-Za-z0-9_]*)(\[[0-9]*\])?;$'
	while IFS= read -r line; do
		if [[ $line == "struct OSClassDescription {" ]]; then
			inside=1
			continue
		fi
		[[ $inside == 1 ]] || continue
		[[ $line == "};" ]] && break
		if [[ $line =~ $member_re ]]; then
			printf '%s\n' "${BASH_REMATCH[1]}"
		fi
	done <"$1"
}
driverkit_fields=$(struct_fields "$ROOT/Kernel/xnu/iokit/DriverKit/IORPC.h")
kernel_fields=$(struct_fields "$ROOT/Kernel/xnu/iokit/IOKit/IORPC.h")
if [[ "$driverkit_fields" != "$kernel_fields" ]]; then
	echo "iig: the two IORPC.h OSClassDescription copies disagree" >&2
	exit 1
fi
if ! grep -q '^	OSClassDescription base;$' "$OUT/DriverKit/OSObject.h"; then
	echo "iig: the OSObject table wrapper is not built on XNU's OSClassDescription" >&2
	exit 1
fi
table_fields=()
inside=0
while IFS= read -r line; do
	if [[ $line == "inline OSClassDescription_OSObject_t OSClassDescription_OSObject = {" ]]; then
		inside=1
		continue
	fi
	[[ $inside == 1 ]] || continue
	[[ $line == "};" ]] && break
	if [[ $line =~ ^[[:space:]]*\.([A-Za-z_][A-Za-z0-9_]*) ]]; then
		table_fields+=("${BASH_REMATCH[1]}")
	fi
done <"$OUT/DriverKit/OSObject.h"
# The table initialises a prefix of OSClassDescription's members by name, in the
# order the kernel declares them; a prefix keeps the layout the kernel's own.
kernel_field_list=()
while IFS= read -r name; do
	kernel_field_list+=("$name")
done <<<"$kernel_fields"
if [[ ${#table_fields[@]} -eq 0 ]]; then
	echo "iig: the generated OSObject table initialises no OSClassDescription field" >&2
	exit 1
fi
for i in "${!table_fields[@]}"; do
	if [[ ${table_fields[i]} != "${kernel_field_list[i]:-}" ]]; then
		echo "iig: OSObject table field $((i + 1)) is '${table_fields[i]}', not '${kernel_field_list[i]:-<none>}'" >&2
		exit 1
	fi
done
echo "iig: OSObject table initialises ${#table_fields[@]} of $(printf '%s\n' "$driverkit_fields" | wc -l | tr -d ' ') OSClassDescription fields in declaration order"
echo "iig: $count headers and their .iig.cpp units compile in kernel mode ($arch)"
