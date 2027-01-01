#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# Runs the NSMethodSignature, NSInvocation and forwarding cases against Apple's
# Foundation and against our NSMethodSignature.m with its parser and frame rules, NSInvocation.m,
# NSInvocationTrampoline.c and NSForwarding.m built under other class names, and compares both
# outputs.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
if [ "$(uname -s)" != Darwin ]; then
    # Every case is compared with Apple's Foundation in the same process. What runs without a
    # Mac is the same classes in the booted system: Tests/images/userland/foundation-*.m.
    echo "foundation_signature: SKIP: the comparison with Apple's Foundation needs a Mac"
    exit 77
fi
mkdir -p "$root/.scratch/foundation_signature"
out=$(mktemp -d "$root/.scratch/foundation_signature/run.XXXXXX")
echo "output in $out"
compiler=$(xcrun --find clang)
SDKROOT=$(xcrun --show-sdk-path)
export SDKROOT
common=(-arch "$(uname -m)" -O1 -w -fobjc-arc -fblocks -fobjc-exceptions -fexceptions -framework Foundation)
ours=("${common[@]}" -fno-objc-arc -D OURS -include "$here/ours.h" -I "$here" -Wno-objc-designated-initializers
    -Wno-objc-protocol-method-implementation)

"$compiler" "${common[@]}" "$here/checks.m" -o "$out/apple"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSMethodSignature.m" -o "$out/signature.o"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSInvocation.m" -o "$out/invocation.o"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSForwarding.m" -o "$out/forwarding.o"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSProxy.m" -o "$out/proxy.o"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSProtocolChecker.m" -o "$out/checker.o"
"$compiler" "${common[@]}" -c "$root/Frameworks/Foundation/src/NSInvocationTrampoline.c" -o "$out/trampoline.o"
"$compiler" "${common[@]}" -c "$root/Frameworks/Foundation/src/NSMethodSignatureParse.c" -o "$out/parse.o"
"$compiler" "${common[@]}" -c "$root/Frameworks/Foundation/src/MethodFrame.c" -o "$out/frame.o"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSKeyValueCoding.m" -o "$out/kvc.o"
"$compiler" "${ours[@]}" -c "$root/Frameworks/Foundation/src/NSKeyValueProxy.m" -o "$out/kvcproxy.o"
"$compiler" "${common[@]}" -D OURS -I "$here" "$here/checks.m" \
    "$out/signature.o" "$out/invocation.o" "$out/forwarding.o" "$out/proxy.o" "$out/checker.o" \
    "$out/trampoline.o" "$out/parse.o" "$out/frame.o" "$out/kvc.o" "$out/kvcproxy.o" -o "$out/ours"

"$out/apple" > "$out/apple.txt"
"$out/ours" > "$out/ours.txt"
# Apple's private single-object set class (__NSSingleObjectSetI) is an immutable NSSet like
# __NSSetI; both outputs name it __NSSetI so the comparison looks at behaviour.
for output in "$out/apple.txt" "$out/ours.txt"; do
    normalized=
    while IFS= read -r line || [ -n "$line" ]; do
        line=${line//OurNSKeyValue/NSKeyValue}
        normalized+="${line//__NSSingleObjectSetI/__NSSetI}"$'\n'
    done < "$output"
    printf '%s' "$normalized" > "$output"
done
if diff -u "$out/apple.txt" "$out/ours.txt" > "$out/diff.txt"; then
    total=$(wc -l < "$out/apple.txt")
    echo "foundation_signature: $total cases, 0 failed"
else
    head -80 "$out/diff.txt"
    echo "foundation_signature: differences found"
    exit 1
fi
