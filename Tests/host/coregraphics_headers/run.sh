#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The public headers of CoreGraphics. The compiler is the judge, and nothing runs
# but check.c: each header has to compile alone in every mode below, and then all
# of them together.
#
# CoreFoundation's headers are the tree's. Two of its patches matter here. 0013
# adds CFCGTypes.h, a new file, which is read out of the patch; 0006 changes the
# default of DEPLOYMENT_RUNTIME_SWIFT, which is set on the command line instead.
# The macOS modes need a few headers that a Linux host does not have: darwin/ has
# stand-ins for them.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
headers="$root/Frameworks/CoreGraphics/include"
list="$root/Docs/spec/CoreGraphics-exports.md"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/coregraphics_headers.XXXXXX")"
echo "coregraphics_headers: output in $out"

mkdir -p "$out/include/CoreFoundation" "$out/source" "$out/log"
cp "$root"/Frameworks/CoreFoundation/Sources/CoreFoundation/include/*.h \
    "$out/include/CoreFoundation/"
if [ -e "$out/include/CoreFoundation/CFCGTypes.h" ]; then
    echo "error: CoreFoundation has its own CFCGTypes.h now; do not read it from the patch" >&2
    exit 1
fi
while IFS= read -r line; do
    case "$line" in
    +++*) ;;
    +*) printf '%s\n' "${line#+}" ;;
    esac
done <"$root/Manifests/CoreFoundation/patches/0013-geometry-types.patch" \
    >"$out/include/CoreFoundation/CFCGTypes.h"

warn=(-Wall -Wextra -Werror -DDEPLOYMENT_RUNTIME_SWIFT=0)
inc=(-I "$headers" -isystem "$out/include")
mac=(-Wstrict-prototypes -ffreestanding -fblocks -isystem "$here/darwin")

modes=(c99 c99-blocks gnu11 gnu11-blocks cxx17 cxx17-blocks
    mac-c mac-arc-arm64 mac-arc-x86_64 mac-objcxx)

# set_flags <mode>: the compiler's arguments for a mode, in `flags`.
set_flags() {
    case "$1" in
    c99) flags=(-x c -std=c99 -fno-blocks -Wstrict-prototypes) ;;
    c99-blocks) flags=(-x c -std=c99 -fblocks -Wstrict-prototypes) ;;
    gnu11) flags=(-x c -std=gnu11 -fno-blocks -Wstrict-prototypes) ;;
    gnu11-blocks) flags=(-x c -std=gnu11 -fblocks -Wstrict-prototypes) ;;
    cxx17) flags=(-xc++ -std=c++17 -fno-blocks) ;;
    cxx17-blocks) flags=(-xc++ -std=c++17 -fblocks) ;;
    mac-c) flags=(-x c -std=gnu11 --target=arm64-graphyx-macos26.5 "${mac[@]}") ;;
    mac-arc-arm64)
        flags=(-x objective-c -std=gnu11 -fobjc-arc --target=arm64-graphyx-macos26.5 "${mac[@]}")
        ;;
    mac-arc-x86_64)
        flags=(-x objective-c -std=gnu11 -fobjc-arc --target=x86_64-graphyx-macos26.5 "${mac[@]}")
        ;;
    mac-objcxx)
        flags=(-x objective-c++ -std=c++17 -fno-objc-arc --target=arm64-graphyx-macos26.5
            "${mac[@]}")
        ;;
    *)
        echo "error: no mode $1" >&2
        exit 2
        ;;
    esac
}

# accepts <mode> <source>: whether the compiler takes the source without a word.
accepts() {
    local flags
    set_flags "$1"
    clang -fsyntax-only "${flags[@]}" "${warn[@]}" "${inc[@]}" "$2"
}

# in_every_mode <source>: the exit status is the number of modes that refuse it.
in_every_mode() {
    local mode refused=0
    for mode in "${modes[@]}"; do
        if ! accepts "$mode" "$1"; then
            echo "FAIL: $1 in mode $mode"
            refused=$((refused + 1))
        fi
    done
    return "$refused"
}

checks=0
failed=0
pids=()
logs=()

# start <name> <command...>: runs in the background; finish collects it.
start() {
    local log="$out/log/$1.log"
    shift
    "$@" >"$log" 2>&1 &
    pids+=($!)
    logs+=("$log")
}

finish() {
    local i status
    for i in "${!pids[@]}"; do
        status=0
        wait "${pids[$i]}" || status=$?
        if [ "$status" -ne 0 ]; then
            failed=$((failed + status))
            cat "${logs[$i]}"
        fi
    done
    pids=()
    logs=()
}

echo "coregraphics_headers: each header alone, and all together, in ${#modes[@]} modes"
everything="$out/source/all-in-reverse.inc"
reverse=
for header in "$headers"/CoreGraphics/*.h; do
    name=${header##*/}
    printf '#include <CoreGraphics/%s>\n' "$name" >"$out/source/$name.inc"
    reverse="#include <CoreGraphics/$name>"$'\n'"$reverse"
    start "$name" in_every_mode "$out/source/$name.inc"
    checks=$((checks + ${#modes[@]}))
done
printf '%s' "$reverse" >"$everything"
start all-in-reverse in_every_mode "$everything"
checks=$((checks + ${#modes[@]}))
finish

echo "coregraphics_headers: layouts, enumerator values and bridging"
for mode in gnu11 mac-c; do
    start "layout-$mode" accepts "$mode" "$here/layout.c"
    checks=$((checks + 1))
done
for mode in mac-arc-arm64 mac-arc-x86_64; do
    start "layout-$mode" accepts "$mode" "$here/layout.c"
    start "bridge-$mode" accepts "$mode" "$here/bridge.m"
    checks=$((checks + 2))
done
finish

# has_encodings <mode>: whether bridge.m's type encodings are those of macOS.
has_encodings() {
    local flags text missing=0
    set_flags "$1"
    clang -S -emit-llvm "${flags[@]}" "${warn[@]}" "${inc[@]}" -o "$out/source/bridge-$1.ll" \
        "$here/bridge.m"
    for text in '{CGVector=dd}' '{CGRect={CGPoint=dd}{CGSize=dd}}' '{CGAffineTransform=dddddd}' \
        '^{CGPath=}' '^{CGColor=}' i I; do
        if ! grep -qF "c\"$text\\00\"" "$out/source/bridge-$1.ll"; then
            echo "FAIL: no type encoding $text in mode $1"
            missing=$((missing + 1))
        fi
    done
    return "$missing"
}
for mode in mac-arc-arm64 mac-arc-x86_64; do
    start "encodings-$mode" has_encodings "$mode"
    checks=$((checks + 7))
done
finish

echo "coregraphics_headers: the declared names against ${list##*/}"
clang -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
    -fsanitize=address,undefined -fno-sanitize-recover=all -o "$out/check" "$here/check.c"
set_flags gnu11-blocks
clang -E "${flags[@]}" "${warn[@]}" "${inc[@]}" -o "$out/source/all.i" \
    "$out/source/CoreGraphics.h.inc"
status=0
text=$("$out/check" "$list" "$out/source/all.i") || status=$?
printf '%s\n' "$text"
# "declarations: N checks, M failed"
words=${text##*declarations: }
checks=$((checks + ${words%% *}))
if [ "$status" -ne 0 ]; then
    words=${words##*checks, }
    failed=$((failed + ${words%% *}))
fi

echo "coregraphics_headers: $checks checks, $failed failed"
[ "$failed" -eq 0 ]
