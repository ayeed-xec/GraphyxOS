#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build the I/O Kit families the disk and network stacks stand on (ADR-201,
# ADR-380), from Apple's published sources: IOPCIFamily.kext, IOStorageFamily.kext
# and IONetworkingFamily.kext. A family has two products, the kext and the
# headers its drivers include, so <out> holds
#
#   IOPCIFamily.kext  IOStorageFamily.kext  IONetworkingFamily.kext
#   include/          IOKit/pci, IOKit/storage, IOKit/network and what iig
#                     writes of the DriverKit classes; a driver passes it as
#                     --include-first
#
# <out> is new for each run.

set -euo pipefail

arch=
kframework=
xnu_src=
iig=
out=
while [ "$#" -gt 0 ]; do
    case $1 in
        --arch) arch=${2:-}; shift 2 ;;
        --kernel-framework) kframework=${2:-}; shift 2 ;;
        --xnu-src) xnu_src=${2:-}; shift 2 ;;
        --iig) iig=${2:-}; shift 2 ;;
        --out) out=${2:-}; shift 2 ;;
        *) echo "error: unknown argument $1" >&2; exit 2 ;;
    esac
done
for value in "$arch" "$kframework" "$xnu_src" "$iig" "$out"; do
    [ -n "$value" ] || { echo "usage: $0 --arch <x86_64|arm64> --kernel-framework <dir> --xnu-src <dir> --iig <iig> --out <new dir>" >&2; exit 2; }
done
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"
FORGE=${FORGE:?set FORGE to the forge binary}
[ ! -e "$out" ] || { echo "error: $out exists; give a new directory" >&2; exit 1; }
mkdir -p "$out"
out=$(cd "$out" && pwd -P)

# The build works on copies: IOPCIFamily takes a patch series.
pci=$out/src/IOPCIFamily
storage=$out/src/IOStorageFamily
networking=$out/src/IONetworkingFamily
mkdir -p "$out/src"
cp -R Kernel/Extensions/IOPCIFamily "$pci"
cp -R Kernel/Extensions/IOStorageFamily "$storage"
cp -R Kernel/Extensions/IONetworkingFamily "$networking"
while read -r entry; do
    case $entry in
        '' | '#'*) continue ;;
    esac
    (cd "$pci" && patchseries -p 1 "$root/Manifests/IOPCIFamily/patches/$entry")
done <Manifests/IOPCIFamily/patches/series

# The headers, under the names Apple's projects install them.
include=$out/include
mkdir -p "$include"/{IOKit/storage,IOKit/pci,IOKit/network,IOKit/perfcontrol,os,DriverKit,PCIDriverKit,BlockStorageDeviceDriverKit}
cp "$pci"/IOKit/pci/*.h "$include/IOKit/pci/"
cp "$storage"/*.h "$include/IOKit/storage/"
cp "$networking"/*.h "$include/IOKit/network/"
# xnu exports this one to families only, not in Kernel.framework.
cp "$xnu_src/iokit/IOKit/perfcontrol/IOPerfControl.h" "$include/IOKit/perfcontrol/"
# Apple's Kernel.framework has AvailabilityVersions' headers too
# (Libraries/AvailabilityVersions/CMakeLists.txt); xnu's own copy is older.
versions=Libraries/AvailabilityVersions
for name in Availability AvailabilityInternal AvailabilityInternalLegacy AvailabilityMacros AvailabilityVersions; do
    "$FORGE" availability preprocess "$versions/availability.dsl" "$versions/templates/$name.h" "$include/$name.h"
done
"$FORGE" availability preprocess "$versions/availability.dsl" "$versions/templates/os_availability.h" "$include/os/availability.h"

interface() { # <framework> <input>
    local stem
    stem=$(basename "$2" .iig)
    "$iig" --def "$2" --header "$include/$1/$stem.h" --impl "$out/src/$stem.iig.cpp" \
        --framework-name "$1" -- --target="$arch-graphyx-macosx" \
        -I "$xnu_src/iokit" -I "$include" -I "$kframework/Headers" -I "$xnu_src/EXTERNAL_HEADERS" \
        -nostdinc -xc++ -std=gnu++2b -D__IIG=1 -DDRIVERKIT_PRIVATE=1
}
interface DriverKit "$xnu_src/iokit/DriverKit/OSObject.iig"
interface PCIDriverKit "$pci/PCIDriverKit/IOPCIDevice.iig"
interface BlockStorageDeviceDriverKit "$storage/BlockStorageDeviceDriverKit/IOUserBlockStorageDevice.iig"

# IOStorageFamily's Info.plist has preprocessor conditions, which Xcode runs.
clang -E -P -traditional-cpp -x c -DTARGET_OS_OSX=1 "$storage/Info.plist" -o "$out/src/IOStorageFamily.plist"
# IONetworkingFamily's Info.plist keeps Xcode's bundle identifier placeholder.
dollar='$'
placeholder="${dollar}(PRODUCT_BUNDLE_IDENTIFIER)"
: > "$out/src/IONetworkingFamily.plist"
while IFS= read -r line || [ -n "$line" ]; do
    printf '%s\n' "${line//"$placeholder"/com.apple.iokit.IONetworkingFamily}" \
        >> "$out/src/IONetworkingFamily.plist"
done < "$networking/Info.plist"

common=(--arch "$arch" --kernel-framework "$kframework" --xnu-src "$xnu_src" --private-first --vendored --no-module
    --include-first "$include" --cflag -Wno-inconsistent-missing-override --cflag -Wno-availability)
FORGE=$FORGE bash Kernel/kext.sh "${common[@]}" --src "$pci" --include-first "$pci" \
    --include-first "$include/PCIDriverKit" \
    --exclude balloc.c --exclude rballoc.c \
    --source "$out/src/IOPCIDevice.iig.cpp" \
    --plist "$pci/Info-IOPCIFamily.plist" --out "$out/IOPCIFamily.kext"
FORGE=$FORGE bash Kernel/kext.sh "${common[@]}" --src "$storage" --include-first "$storage" \
    --include-first "$include/BlockStorageDeviceDriverKit" \
    --source "$out/src/IOUserBlockStorageDevice.iig.cpp" \
    --plist "$out/src/IOStorageFamily.plist" --out "$out/IOStorageFamily.kext"
FORGE=$FORGE bash Kernel/kext.sh "${common[@]}" --cflag -D__PRIVATE_SPI__ \
    --src "$networking" --include-first "$networking" \
    --plist "$out/src/IONetworkingFamily.plist" --out "$out/IONetworkingFamily.kext"
