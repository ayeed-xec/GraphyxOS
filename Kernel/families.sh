#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build the I/O Kit families the disk, network and display stacks stand on
# (ADR-201, ADR-380, ADR-610), from Apple's published sources: IOPCIFamily.kext,
# IOStorageFamily.kext, IONetworkingFamily.kext, IOGraphicsFamily.kext,
# IOHIDFamily.kext (ADR-622) and IOUSBFamily.kext (ADR-630). A family has two products, the kext and the headers
# its drivers include, so <out> holds
#
#   IOPCIFamily.kext  IOStorageFamily.kext  IONetworkingFamily.kext
#   IOGraphicsFamily.kext  IOHIDFamily.kext  IOHIDEventDriver.kext
#   IOHIDEventDriverSafeBoot.kext
#   IOUSBFamily.kext  AppleUSBHub.kext  IOUSBCompositeDriver.kext
#   IOUSBHIDDriver.kext  IOUSBHIDDriverSafeBoot.kext  AppleUSBMergeNub.kext
#   IOUSBUserClient.kext
#   include/          IOKit/pci, IOKit/storage, IOKit/network, IOKit/graphics,
#                     IOKit/i2c, IOKit/usb and what iig writes of the DriverKit classes; a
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

# The build works on copies: IOPCIFamily, IOGraphicsFamily,
# IOHIDFamily and IOUSBFamily take a patch series.
pci=$out/src/IOPCIFamily
storage=$out/src/IOStorageFamily
networking=$out/src/IONetworkingFamily
graphics=$out/src/IOGraphicsFamily
hid=$out/src/IOHIDFamily
hid_events=$out/src/IOHIDEventHeaders
usb=$out/src/IOUSBFamily
usb_drivers=(AppleUSBHub IOUSBCompositeDriver IOUSBHIDDriver AppleUSBMergeNub IOUSBUserClient)
mkdir -p "$out/src"
cp -R Kernel/Extensions/IOPCIFamily "$pci"
cp -R Kernel/Extensions/IOStorageFamily "$storage"
cp -R Kernel/Extensions/IONetworkingFamily "$networking"
cp -R Kernel/Extensions/IOGraphicsFamily "$graphics"
cp -R Kernel/Extensions/IOHIDFamily "$hid"
cp -R Kernel/Extensions/IOHIDEventHeaders "$hid_events"
# Of the USB tree only what is built: its controller drivers are left where they are (ADR-630).
mkdir -p "$usb"
cp Kernel/Extensions/IOUSBFamily/IOUSBFamilyInfoPlist.pch "$usb/"
for name in IOUSBFamily "${usb_drivers[@]}"; do
    cp -R "Kernel/Extensions/IOUSBFamily/$name" "$usb/$name"
done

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
patch_series IOHIDFamily "$hid"
patch_series IOHIDEventHeaders "$hid_events"
patch_series IOUSBFamily "$usb"

# The headers, under the names Apple's projects install them.
include=$out/include
mkdir -p "$include"/{IOKit/storage,IOKit/pci,IOKit/network,IOKit/graphics,IOKit/i2c,IOKit/hid,IOKit/hidevent,IOKit/hidsystem,IOKit/perfcontrol,os,DriverKit,PCIDriverKit,HIDDriverKit,BlockStorageDeviceDriverKit}
cp "$pci"/IOKit/pci/*.h "$include/IOKit/pci/"
cp "$storage"/*.h "$include/IOKit/storage/"
cp "$networking"/*.h "$include/IOKit/network/"
cp "$graphics"/IOGraphicsFamily/IOKit/graphics/*.h "$include/IOKit/graphics/"
cp "$graphics"/IOGraphicsFamily/IOKit/i2c/*.h "$include/IOKit/i2c/"
# Ours, beside the family's: what a framebuffer driver says about its modes, and
# the connection that swaps buffers (ADR-612, ADR-616).
cp Kernel/Extensions/IOGraphicsFamily-support/include/IOFramebuffer{Modes,Swap}.h "$include/IOKit/graphics/"
# Apple installs the headers of the HID family under two names, and the types of a
# device and of an event service for drivers outside the kernel too.
for name in hid hidevent; do
    cp "$hid"/IOHIDFamily/*.h "$hid_events"/IOHIDFamily/*.h "$include/IOKit/$name/"
done
cp "$hid"/IOHIDSystem/IOKit/hidsystem/*.h "$hid"/IOHIDSystem/*.h \
    "$hid/IOHIDFamily/IOHIDUsageTables.h" "$include/IOKit/hidsystem/"
cp "$hid"/IOHIDFamily/IOHID{Device,EventService}Types.h "$include/HIDDriverKit/"
mkdir -p "$include/IOKit/usb"
cp "$usb"/*/Headers/*.h "$include/IOKit/usb/"
# Two headers of the ACPI family, for the USB family alone: the PCI family turns its own use of
# ACPI on when it can include them (ADR-632).
acpi=$out/src/acpi
mkdir -p "$acpi/IOKit/acpi"
cp Kernel/Extensions/IOACPIFamily/*.h "$acpi/IOKit/acpi/"
# xnu exports this one to families only, not in Kernel.framework.
cp "$xnu_src/iokit/IOKit/perfcontrol/IOPerfControl.h" "$include/IOKit/perfcontrol/"
# Apple's Kernel.framework has AvailabilityVersions' headers too
# (Libraries/AvailabilityVersions/CMakeLists.txt); xnu's own copy is older.
versions=Libraries/AvailabilityVersions
for name in Availability AvailabilityInternal AvailabilityInternalLegacy AvailabilityMacros AvailabilityVersions; do
    "$FORGE" availability preprocess "$versions/availability.dsl" "$versions/templates/$name.h" "$include/$name.h"
done
"$FORGE" availability preprocess "$versions/availability.dsl" "$versions/templates/os_availability.h" "$include/os/availability.h"

interface() { # <framework> <input> [flag...]
    local stem
    stem=$(basename "$2" .iig)
    local framework=$1 input=$2
    shift 2
    "$iig" --def "$input" --header "$include/$framework/$stem.h" --impl "$out/src/$stem.iig.cpp" \
        --framework-name "$framework" -- --target="$arch-graphyx-macosx" \
        -I "$xnu_src/iokit" -I "$include" -I "$kframework/Headers" -I "$xnu_src/EXTERNAL_HEADERS" \
        -nostdinc -xc++ -std=gnu++2b -D__IIG=1 -DDRIVERKIT_PRIVATE=1 "$@"
}
interface DriverKit "$xnu_src/iokit/DriverKit/OSObject.iig"
interface PCIDriverKit "$pci/PCIDriverKit/IOPCIDevice.iig"
interface BlockStorageDeviceDriverKit "$storage/BlockStorageDeviceDriverKit/IOUserBlockStorageDevice.iig"
for name in IOHIDDevice IOHIDInterface IOHIDEventService; do
    # iig gives the word KERNEL a meaning that the headers these include do not
    # expect, so they are read before.
    interface HIDDriverKit "$hid/HIDDriverKit/$name.iig" -I "$hid" \
        -isystem Libraries/TargetConditionals/include \
        -include DriverKit/IOTypes.h -include TargetConditionals.h
done

# IOStorageFamily's Info.plist has preprocessor conditions, which Xcode runs. -undef: a
# word such as `unix` in a property list is not a macro.
clang -E -P -undef -traditional-cpp -x c -DTARGET_OS_OSX=1 "$storage/Info.plist" -o "$out/src/IOStorageFamily.plist"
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
# These have three: a version from Apple's build, which the release does not name, so
# it is the release's own number, and a copyright line that nothing reads. One has a
# condition too, for a feature that no published header turns on.
for name in IOHIDFamily IOHIDEventDriver IOHIDEventDriverSafeBoot; do
    clang -E -P -undef -traditional-cpp -x c "$hid/IOHIDFamily/Info-$name.plist" -o "$out/src/$name.0.plist"
    fill_placeholder PRODUCT_BUNDLE_IDENTIFIER "com.apple.iokit.$name" \
        "$out/src/$name.0.plist" "$out/src/$name.1.plist"
    fill_placeholder IOHIDFAMILY_VERSION 2238.120.5 \
        "$out/src/$name.1.plist" "$out/src/$name.2.plist"
    fill_placeholder IOHIDFAMILY_COPYRIGHT "Apple Inc." \
        "$out/src/$name.2.plist" "$out/src/$name.plist"
done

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
# IOHIDFamily and IOHIDSystem are one kext, as in macOS (Docs/spec/iohid.md).
support=$root/Kernel/Extensions/IOHIDFamily-support
sources=()
for source in "$hid"/IOHIDSystem/*.cpp "$out"/src/IOHID{Device,Interface,EventService}.iig.cpp; do
    sources+=(--source "$source")
done
FORGE=$FORGE bash Kernel/kext.sh "${common[@]}" \
    --src "$hid/IOHIDFamily" --library-src "$hid/IOHIDSystem/IOHIDDescriptorParser" \
    --include-first "$support/include" \
    --include-first "$hid/IOHIDFamily" --include-first "$hid_events/IOHIDFamily" \
    --include-first "$hid/IOHIDSystem" --include-first "$hid/IOHIDSystem/IOHIDDescriptorParser" \
    --include-first "$hid/IOHIDSystem/IOKit/hidsystem" --include-first "$include/HIDDriverKit" \
    "${sources[@]}" \
    --plist "$out/src/IOHIDFamily.plist" --out "$out/IOHIDFamily.kext"

# Two bundles without code say which devices its event driver takes. macOS gives
# keyboards and mice to a driver outside the kernel and uses the second when that
# cannot run; we have none, so ours are always both there (ADR-624).
for name in IOHIDEventDriver IOHIDEventDriverSafeBoot; do
    mkdir -p "$out/$name.kext/Contents"
    cp "$out/src/$name.plist" "$out/$name.kext/Contents/Info.plist"
    echo "kext: $out/$name.kext"
done

# The USB family and the drivers above it. Their property lists take the versions from the
# file that Xcode would include first.
for name in IOUSBFamily "${usb_drivers[@]}"; do
    clang -E -P -undef -traditional-cpp -x c -imacros "$usb/IOUSBFamilyInfoPlist.pch" \
        -DIOUSBLIB_PATH=IOUSBFamily.kext/Contents/PlugIns/IOUSBLib.bundle \
        "$usb/$name/$name.plist" -o "$out/src/$name.plist"
    FORGE=$FORGE bash Kernel/kext.sh "${common[@]}" --src "$usb/$name/Classes" \
        --include-first "$usb/$name/Headers" --include-first "$usb/IOUSBFamily/Headers" \
        --include-first "$usb/IOUSBUserClient/Headers" --include-first "$usb" \
        --include-first "$acpi" \
        --plist "$out/src/$name.plist" --out "$out/$name.kext"
done

# The list of IOUSBHIDDriver has boot keyboards alone. This bundle without code has the mice
# and every other HID interface.
mkdir -p "$out/IOUSBHIDDriverSafeBoot.kext/Contents"
clang -E -P -undef -traditional-cpp -x c -imacros "$usb/IOUSBFamilyInfoPlist.pch" \
    "$usb/IOUSBHIDDriver/IOUSBHIDDriverSafeBoot.plist" \
    -o "$out/IOUSBHIDDriverSafeBoot.kext/Contents/Info.plist"
echo "kext: $out/IOUSBHIDDriverSafeBoot.kext"
