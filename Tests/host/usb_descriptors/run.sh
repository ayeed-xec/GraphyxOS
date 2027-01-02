#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for the checks that our patches put before the descriptors of a USB device
# (ADR-634): clang and gcc-14, address and undefined sanitizers, and a fuzzer.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/usb_descriptors.XXXXXX")"

clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
# The parts we build, by name: Apple's driver of this controller in there is not touched (ADR-630).
mkdir "$out/src"
for part in IOUSBFamily AppleUSBHub IOUSBCompositeDriver IOUSBHIDDriver AppleUSBMergeNub \
    IOUSBUserClient; do
    cp -R "$root/Kernel/Extensions/IOUSBFamily/$part" "$out/src/$part"
done
patches="$root/Manifests/IOUSBFamily/patches"
while read -r entry; do
    case $entry in
        '' | '#'*) continue ;;
    esac
    (cd "$out/src" && "$out/patchseries" -p 1 "$patches/$entry")
done <"$patches/series"

# A reader that goes around the checks would make them worth nothing.
for use in "IOUSBFamily/Classes/IOUSBDevice.cpp USBConfigurationDescriptorCheck" \
    "IOUSBFamily/Classes/IOUSBDevice.cpp USBStringDescriptorLength" \
    "IOUSBHIDDriver/Classes/IOUSBHIDDriver.cpp USBHIDDescriptorsOwned"; do
    grep -aq "${use##* }(" "$out/src/${use%% *}" || {
        echo "usb_descriptors: ${use%% *} does not call ${use##* }" >&2
        exit 1
    }
done

# build <compiler> <output> <main source> [flag...]
build() {
    local cc=$1 output=$2 main=$3
    shift 3
    "$cc" -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all "$@" \
        -Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes -Wmissing-prototypes \
        -I "$here" -I "$out/src/IOUSBFamily/Headers" -o "$output" "$main" "$here/walk.c"
}

if [ -n "${FUZZ_OUT:-}" ]; then
    build clang "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    mv "$out/fuzz" "$FUZZ_OUT/descriptors"
    echo "-max_len=512 -timeout=5" >"$FUZZ_OUT/descriptors.flags"
    exit 0
fi

build clang "$out/check-clang" "$here/check.c"
"$out/check-clang"
if command -v gcc-14 >/dev/null 2>&1; then
    build gcc-14 "$out/check-gcc" "$here/check.c"
    "$out/check-gcc"
else
    echo "usb_descriptors: PARTIAL SKIP gcc-14: not installed"
fi
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    build clang "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    (cd "$out" && ./fuzz -max_total_time="${FUZZ_SECONDS:-5}" -max_len=512 -timeout=5) \
        >"$out/fuzz.log" 2>&1 || {
        tail -n 25 "$out/fuzz.log" >&2
        exit 1
    }
    tail -n 1 "$out/fuzz.log"
else
    echo "usb_descriptors: PARTIAL SKIP fuzzer: this clang has none"
fi
echo "usb_descriptors: all checks passed"
