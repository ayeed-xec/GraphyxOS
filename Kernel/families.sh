#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build the I/O Kit families the disk, network and display stacks stand on
# (ADR-201, ADR-380, ADR-610), from Apple's published sources: IOPCIFamily.kext,
# IOStorageFamily.kext, IONetworkingFamily.kext and IOGraphicsFamily.kext. A
# family has two products, the kext and the headers its drivers include, so <out>
# holds
#
#   IOPCIFamily.kext  IOStorageFamily.kext  IONetworkingFamily.kext
#   IOGraphicsFamily.kext
#   include/          IOKit/pci, IOKit/storage, IOKit/network, IOKit/graphics,
#                     IOKit/i2c and what iig writes of the DriverKit classes; a
#                     driver passes it as --include-first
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

# The build works on copies: IOPCIFamily and IOGraphicsFamily take a patch series.
pci=$out/src/IOPCIFamily
storage=$out/src/IOStorageFamily
networking=$out/src/IONetworkingFamily
graphics=$out/src/IOGraphicsFamily
mkdir -p "$out/src"
cp -R Kernel/Extensions/IOPCIFamily "$pci"
cp -R Kernel/Extensions/IOStorageFamily "$storage"
cp -R Kernel/Extensions/IONetworkingFamily "$networking"
cp -R Kernel/Extensions/IOGraphicsFamily "$graphics"
patch_series() { # <component> <copy>
    local entry
    while read -r entry; do
        case $entry in
            '' | '#'*) continue ;;
        esac
        (cd "$2" && patchseries -p 1 "$root/Manifests/$1/patches/$entry")
    done <"Manifests/$1/patches/series"
}
patch_series IOPCIFamily "$pci"
patch_series IOGraphicsFamily "$graphics"

# The headers, under the names Apple's projects install them.
include=$out/include
mkdir -p "$include"/{IOKit/storage,IOKit/pci,IOKit/network,IOKit/graphics,IOKit/i2c,IOKit/perfcontrol,os,DriverKit,PCIDriverKit,BlockStorageDeviceDriverKit}
cp "$pci"/IOKit/pci/*.h "$include/IOKit/pci/"
cp "$storage"/*.h "$include/IOKit/storage/"
cp "$networking"/*.h "$include/IOKit/network/"
cp "$graphics"/IOGraphicsFamily/IOKit/graphics/*.h "$include/IOKit/graphics/"
cp "$graphics"/IOGraphicsFamily/IOKit/i2c/*.h "$include/IOKit/i2c/"
# Ours, beside the family's: what a framebuffer driver says about its modes, and
# the connection that swaps buffers (ADR-612, ADR-616).
cp Kernel/Extensions/IOGraphicsFamily-support/include/IOFramebuffer{Modes,Swap}.h "$include/IOKit/graphics/"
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
# The other two keep a placeholder that Xcode fills in: the bundle identifier, and
# the version, which is the number of the release.
fill_placeholder() { # <name> <value> <input> <output>
    local dollar='$' line placeholder
    placeholder="${dollar}($1)"
    while IFS= read -r line || [ -n "$line" ]; do
        printf '%s\n' "${line//"$placeholder"/$2}"
    done <"$3" >"$4"
}
fill_placeholder PRODUCT_BUNDLE_IDENTIFIER com.apple.iokit.IONetworkingFamily \
    "$networking/Info.plist" "$out/src/IONetworkingFamily.plist"
fill_placeholder CURRENT_PROJECT_VERSION 600 \
    "$graphics/Info-IOGraphicsFamily.plist" "$out/src/IOGraphicsFamily.plist"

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
# The flags are those of Apple's project. The sources test TARGET_CPU_X86_64 with
# #ifdef, so TargetConditionals.h, which defines it as 0 on arm64, goes first.
support=$root/Kernel/Extensions/IOGraphicsFamily-support
FORGE=$FORGE bash Kernel/kext.sh "${common[@]}" --start IOGraphicsFamilyModuleStart \
    --src "$graphics/IOGraphicsFamily" --library-src "$support/src" \
    --include-first "$support/include" \
    --include-first "$graphics/IOGraphicsFamily" \
    --include-first "$graphics/IOGraphicsFamily/IOKit/graphics/tl" \
    --include-first "$graphics/IONDRVSupport" --include-first "$graphics/GTrace/Kernel" \
    --cflag -include --cflag TargetConditionals.h --cflag -ftrivial-auto-var-init=pattern \
    --define DEBG_CATEGORIES_BUILD=0 --define NDEBUG \
    --define GTRACE_IMPL=1 \
    --source "$graphics/GTrace/Kernel/GTrace.cpp" \
    --source "$graphics/IOGraphicsFamily/IOKit/graphics/tl/osmemory.cpp" \
    --plist "$out/src/IOGraphicsFamily.plist" --out "$out/IOGraphicsFamily.kext"
