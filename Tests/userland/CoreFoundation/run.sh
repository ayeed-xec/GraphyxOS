#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds CoreFoundation.framework for x86_64 and arm64 and, for each, checks
# that the framework:
#
#   1. is an MH_DYLIB with install name
#      /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation
#      and version 150.0.0 (current and compatibility);
#   2. loads exactly /usr/lib/libSystem.B.dylib and /usr/lib/system/libcorecrypto.dylib;
#   3. links honestly: every undefined symbol not exported by a staged sysroot
#      dylib is one of the gaps declared in Manifests/known-gaps.toml;
#   4. exports exactly the symbols in Docs/spec/CoreFoundation-exports.md;
#   5. exports a core set of the public API;
#   6. syntax-checks the staged public CoreFoundation headers;
#   7. compiles and links the GRAPHYX smoke program Tests/userland/CoreFoundation/smoke.c
#      against the framework (execution needs a booted GRAPHYX system).
#
# Each forge invocation writes into a fresh directory under
# ${BUILD_DIR:-$root/build}/tests (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "CoreFoundation: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/CoreFoundation.XXXXXX")

passed=0
failed=0
check() {
    local what=$1
    shift
    if "$@" >"$out/check.log" 2>&1; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAIL: $what" >&2
        head -n 20 "$out/check.log" >&2
    fi
}

identity() {
    local headers dylib_id mh ftype
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    dylib_id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers") || return 1
    mh=$(grep -m1 '^MH_MAGIC' <<<"$headers") || return 1
    read -r _ _ _ _ ftype _ <<<"$mh"
    [ "$ftype" = DYLIB ] &&
        grep -q 'name /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation ' <<<"$dylib_id" &&
        grep -q 'current version 150.0.0' <<<"$dylib_id" &&
        grep -q 'compatibility version 150.0.0' <<<"$dylib_id"
}

loads() {
    local headers load count
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    count=$(grep -c 'cmd LC_LOAD_DYLIB' <<<"$headers" || true)
    if [ "$count" -ne 2 ]; then
        echo "LC_LOAD_DYLIB count: $count"
        return 1
    fi
    load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers") || return 1
    grep -q 'name /usr/lib/libSystem.B.dylib ' <<<"$load" &&
        grep -q 'name /usr/lib/system/libcorecrypto.dylib ' <<<"$load"
}

# expected_gaps <arch>: the symbols CoreFoundation imports that no staged
# sysroot dylib exports, as declared for that target in
# Manifests/known-gaps.toml.
expected_gaps() {
    local arch=$1 comp="" tgt="" insym=0 line rest s
    while IFS= read -r line; do
        case $line in
        '[['*) comp=""; tgt=""; insym=0 ;;
        'component = '*) comp=${line#component = } ;;
        'target = '*) tgt=${line#target = } ;;
        'symbols = ['*) insym=1 ;;
        esac
        if [ "$insym" -eq 1 ]; then
            rest=$line
            while [[ $rest == *'"'*'"'* ]]; do
                rest=${rest#*\"}
                s=${rest%%\"*}
                if [ "$comp" = '"CoreFoundation"' ] && [ "$tgt" = "\"$arch\"" ]; then
                    printf '%s\n' "$s"
                fi
                rest=${rest#*\"}
            done
            case $line in *']'*) insym=0 ;; esac
        fi
    done < "$root/Manifests/known-gaps.toml" | LC_ALL=C sort -u
}

link_gaps() {
    local dylib=$1 build=$2 sysroot=$2/sysroot arch=${2##*/}
    local imports exports gaps
    imports=$(llvm-nm -u "$dylib" | LC_ALL=C sort -u) || return 1
    exports=$(
        llvm-nm -gUj "$dylib"
        for f in "$sysroot"/*/usr/lib/*.dylib "$sysroot"/*/usr/lib/system/*.dylib; do
            [ -f "$f" ] && llvm-nm -gUj "$f" 2>/dev/null
        done
    ) || return 1
    gaps=$(comm -23 <(printf '%s\n' "$imports") <(printf '%s\n' "$exports" | LC_ALL=C sort -u))
    diff -u <(expected_gaps "$arch") <(printf '%s\n' "$gaps" | LC_ALL=C sort -u)
}

exports() {
    local dylib=$1 defined symbol
    shift
    defined=$(llvm-nm -gUj "$dylib")
    for symbol in "$@"; do
        if ! grep -qxF -- "$symbol" <<<"$defined"; then
            echo "missing export: $symbol"
            return 1
        fi
    done
}

core_exports() {
    exports "$1" \
        _CFStringCreateWithCString _CFStringGetLength _CFStringGetCString \
        _CFArrayCreate _CFArrayGetCount _CFArrayGetValueAtIndex \
        _CFDictionaryCreate _CFDictionaryGetValue _CFDictionaryGetCount \
        _CFNumberCreate _CFNumberGetValue _CFDataCreate _CFDataGetBytePtr \
        _CFSetCreate _CFSetContainsValue \
        _CFRunLoopGetCurrent _CFRunLoopRunInMode _CFRunLoopAddSource \
        _CFURLCreateWithString _CFURLGetTypeID \
        _CFUUIDCreate _CFUUIDCreateString _CFUUIDGetTypeID \
        _CFPropertyListCreateWithData _CFPropertyListCreateData \
        _CFErrorCreate _CFErrorGetCode \
        _CFMessagePortCreateLocal _CFMessagePortCreateRemote \
        _CFPreferencesCopyAppValue _CFPreferencesSetAppValue \
        _CFBundleGetMainBundle _CFBundleGetIdentifier \
        _CFReadStreamCreate _CFWriteStreamCreate \
        _CFSocketCreate _CFMachPortCreate \
        _CFAllocatorGetDefault _CFAllocatorAllocate \
        _CFGetRetainCount _CFRetain _CFRelease \
        _kCFTypeArrayCallBacks _kCFTypeDictionaryKeyCallBacks \
        _kCFTypeDictionaryValueCallBacks _kCFBooleanTrue _kCFBooleanFalse
}

export_list() {
    "$root/Tools/ci/exports.sh" --build-dir "$out" --archs "$1-graphyx"
}

# headers_probe <arch> <build-dir>: syntax-checks the staged public
# CoreFoundation headers for the target.
headers_probe() {
    local arch=$1 build=$2 sysroot=$2/sysroot dir probe=$out/probe-$1.c
    local -a flags=(--target="$arch-graphyx-macosx26.5" -nostdlibinc -fblocks -std=gnu11)
    for dir in "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
        [ -d "$dir/usr/local/include" ] && flags+=(-isystem "$dir/usr/local/include")
        [ -d "$dir/System/Library/Frameworks" ] && flags+=(-F "$dir/System/Library/Frameworks")
    done
    cat > "$probe" <<'EOF'
#include <CoreFoundation/CoreFoundation.h>
#include <CoreFoundation/CFString.h>
#include <CoreFoundation/CFArray.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFSet.h>
#include <CoreFoundation/CFBag.h>
#include <CoreFoundation/CFNumber.h>
#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFDate.h>
#include <CoreFoundation/CFURL.h>
#include <CoreFoundation/CFUUID.h>
#include <CoreFoundation/CFError.h>
#include <CoreFoundation/CFRunLoop.h>
#include <CoreFoundation/CFMachPort.h>
#include <CoreFoundation/CFMessagePort.h>
#include <CoreFoundation/CFBundle.h>
#include <CoreFoundation/CFPreferences.h>
#include <CoreFoundation/CFPropertyList.h>
#include <CoreFoundation/CFStream.h>
#include <CoreFoundation/CFSocket.h>
#include <CoreFoundation/CFPlugIn.h>
#include <CoreFoundation/CFUserNotification.h>
#include <CoreFoundation/CFCharacterSet.h>
#include <CoreFoundation/CFBinaryHeap.h>
#include <CoreFoundation/CFTree.h>
#include <CoreFoundation/CFXMLParser.h>

void probe(void)
{
    CFStringRef s = CFStringCreateWithCString(NULL, "probe", kCFStringEncodingUTF8);
    CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFURLRef u = CFURLCreateWithString(NULL, s, NULL);
    CFRunLoopTimerRef t = CFRunLoopTimerCreate(NULL, 0, 0, 0, 0, NULL, NULL);
    CFMessagePortRef m = CFMessagePortCreateLocal(NULL, s, NULL, NULL, NULL);
    CFArrayAppendValue(a, s);
    CFDictionarySetValue(d, s, u);
    CFRelease(m);
    CFRelease(t);
    CFRelease(u);
    CFRelease(d);
    CFRelease(a);
    CFRelease(s);
}
EOF
    clang "${flags[@]}" -fsyntax-only "$probe"
}

# smoke_probe <arch> <build-dir>: compiles and links the GRAPHYX smoke program
# against the framework and checks the linked Mach-O loads CoreFoundation.
smoke_probe() {
    local arch=$1 build=$2 sysroot=$2/sysroot
    local dylib=$build/CoreFoundation/CoreFoundation.framework/Versions/A/CoreFoundation
    local obj=$out/smoke-$arch.o exe=$out/cf-smoke-$arch dir load mh ftype
    local -a flags=(--target="$arch-graphyx-macosx26.5" -ffreestanding -fno-builtin
        -nostdlibinc -isysroot "$sysroot" -fblocks -fconstant-cfstrings
        -fno-stack-protector -Os)
    for dir in "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
        [ -d "$dir/usr/local/include" ] && flags+=(-isystem "$dir/usr/local/include")
        [ -d "$dir/System/Library/Frameworks" ] && flags+=(-F "$dir/System/Library/Frameworks")
    done
    clang "${flags[@]}" -c "$here/smoke.c" -o "$obj" || return 1
    ld64.lld -arch "$arch" -platform_version macos 26.5 26.5 -fixup_chains \
        -e __start -o "$exe" "$obj" "$dylib" -L "$sysroot/reexports" || return 1
    mh=$(llvm-objdump --macho --private-headers "$exe" | grep -m1 '^MH_MAGIC') || return 1
    read -r _ _ _ _ ftype _ <<<"$mh"
    [ "$ftype" = EXECUTE ] || return 1
    load=$(llvm-objdump --macho --dylibs-used "$exe") || return 1
    [ "$(grep -c '^	' <<<"$load")" -eq 1 ] || {
        printf '%s\n' "$load"
        return 1
    }
    grep -q '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation' <<<"$load"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" CoreFoundation >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "CoreFoundation: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 7))
        continue
    fi
    dylib=$out/$arch-graphyx/CoreFoundation/CoreFoundation.framework/Versions/A/CoreFoundation
    check "$arch: identity" identity "$dylib"
    check "$arch: loads only libSystem.B and libcorecrypto" loads "$dylib"
    check "$arch: link gaps match known-gaps.toml" link_gaps "$dylib" "$out/$arch-graphyx"
    check "$arch: exports match Docs/spec/CoreFoundation-exports.md" export_list "$arch" "$dylib"
    check "$arch: core exports" core_exports "$dylib"
    check "$arch: public headers probe" headers_probe "$arch" "$out/$arch-graphyx"
    check "$arch: smoke program compiles and links" smoke_probe "$arch" "$out/$arch-graphyx"
done

echo "CoreFoundation: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
