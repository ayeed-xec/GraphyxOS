#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for the elements of IOHIDFamily with our patch series (ADR-623):
# what becomes of a descriptor, and of the reports that follow it. clang and
# gcc-14, address and undefined sanitizers, every allocation failing in turn,
# and a fuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/iohid_elements.XXXXXX")"

clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
cp -R "$root/Kernel/Extensions/IOHIDFamily" "$out/src"
patches="$root/Manifests/IOHIDFamily/patches"
while read -r entry; do
    case $entry in
        '' | '#'*) continue ;;
    esac
    (cd "$out/src" && "$out/patchseries" -p 1 "$patches/$entry")
done <"$patches/series"

family="$out/src/IOHIDFamily"
parser="$out/src/IOHIDSystem/IOHIDDescriptorParser"

# The two files under test see our kernel.h and queue.h wherever they ask for the kernel.
mkdir -p "$out/code" "$out/include"/{IOKit/graphics,libkern/c++,os,mach,device}
cp "$family"/IOHIDElement{Private,Container}.{h,cpp} "$family"/IOHID{Element,LibUserClient}.h \
    "$family"/IOHID{DescriptorParserPrivate,PrivateKeys,UsageTables}.h \
    "$family"/{AppleHIDUsageTables,IOHIDUsagePairSet}.h "$out/code"
ln -s "$family" "$out/include/IOKit/hid"
ln -s "$out/src/IOHIDSystem/IOKit/hidsystem" "$out/include/IOKit/hidsystem"
for header in AssertMacros.h os/overflow.h device/device_types.h \
    mach/{boolean,message,port,vm_types,mach_types}.h libkern/{OSAtomic,OSTypes}.h \
    libkern/c++/{OSObject,OSArray,OSData}.h IOKit/graphics/IOGraphicsTypes.h \
    IOKit/IO{Lib,RegistryEntry,BufferMemoryDescriptor,Return,Message,SharedLock}.h; do
    echo '#include "kernel.h"' >"$out/include/$header"
done
for header in Debug Device FamilyPrivate FamilyTrace; do
    echo '#include "kernel.h"' >"$out/code/IOHID$header.h"
done
for header in EventQueue ReportElementQueue; do
    echo '#include "queue.h"' >"$out/code/IOHID$header.h"
done
types="$root/Tests/host/iohid_descriptor/include"
inc=(-I "$here" -isystem "$out/code" -isystem "$out/include" -isystem "$out/include/IOKit/hidsystem"
     -isystem "$types")
# shellcheck disable=SC2054 # the commas belong to the flag
san=(-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all)
# Three things that C++ leaves open and our compiler and processors do as Apple's code expects:
# the values that programs share start at any multiple of 4, a negative number is shifted to the
# left, and the type of a collection is any byte.
# shellcheck disable=SC2054 # the commas belong to the flag
theirs=(-w -fpermissive -fno-sanitize=alignment,shift,enum)
warn=(-Wall -Wextra -Werror -Wshadow)

# build <C compiler> <C++ compiler> <output> <main source> [flag...]
build() {
    local cc=$1 cxx=$2 output=$3 main=$4 objects=() source object
    shift 4
    mkdir -p "$output.d"
    # Apple's code; its warnings are not ours.
    for source in "$parser"/*.c; do
        object="$output.d/$(basename "$source" .c).o"
        "$cc" -std=gnu11 "${san[@]}" "$@" -w -include "$types/IOKit/IOTypes.h" \
            -Dcalloc=parser_calloc -isystem "$types" -isystem "$out/include/IOKit/hidsystem" \
            -isystem "$family" -c -o "$object" "$source"
        objects+=("$object")
    done
    for source in "$out/code"/*.cpp; do
        object="$output.d/$(basename "$source" .cpp).o"
        "$cxx" -std=gnu++17 "${san[@]}" "$@" "${theirs[@]}" -include kernel.h "${inc[@]}" -c \
            -o "$object" "$source"
        objects+=("$object")
    done
    "$cxx" -std=gnu++17 "${san[@]}" "$@" "${warn[@]}" "${inc[@]}" -o "$output" "$main" \
        "$here/device.cpp" "${objects[@]}"
}

checks() { # <C compiler> <C++ compiler>
    build "$1" "$2" "$out/check-$1" "$here/check.cpp"
    "$out/check-$1"
}
fuzz() {
    build clang clang++ "$out/fuzz" "$here/fuzz.cpp" -fsanitize=fuzzer
    (cd "$out" && ./fuzz -max_total_time="${FUZZ_SECONDS:-5}" -max_len=512 -timeout=5)
}

# The parts share nothing but the patched source, so they run side by side.
parts=()
part() { # <name> <command...>
    local name=$1
    shift
    (set -e; "$@") >"$out/$name.log" 2>&1 &
    parts+=("$name:$!")
}
part clang checks clang clang++
if command -v g++-14 >/dev/null 2>&1; then
    part gcc-14 checks gcc-14 g++-14
else
    echo "iohid_elements: PARTIAL SKIP gcc-14: not installed"
fi
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    part fuzz fuzz
else
    echo "iohid_elements: PARTIAL SKIP fuzzer: this clang has none"
fi
bad=0
for entry in "${parts[@]}"; do
    status=0
    wait "${entry##*:}" || status=$?
    tail -n 25 "$out/${entry%%:*}.log"
    if [ "$status" -ne 0 ]; then
        echo "iohid_elements: ${entry%%:*} failed with status $status" >&2
        bad=1
    fi
done
[ "$bad" = 0 ] || exit 1
echo "iohid_elements: all checks passed"
