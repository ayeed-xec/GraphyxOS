#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the CFString literal check on the build host with clang and runs it.
#
# CFString.c and NSString.c compile against the seam: -nostdinc plus only the
# headers the framework may see, so a normal C program's stdio cannot leak in.
# NSString.c includes Foundation.h, which pulls CoreGraphics.h, so that public
# include directory joins the three seam -I flags.
#
# literal.m compiles as plain Objective-C and links with no Foundation and no
# Apple libobjc. It is compiled with the parity target's Objective-C ABI, so even
# a Linux host emits the constant-string form our CFString reads. Its undefined
# __CFConstantStringClassReference is satisfied by NSString.o, and the linker
# prefers that strong definition to CFString.o's weak fallback. main.c then
# compiles normally and drives both objects.
#
# Everything lands under .scratch/cf-string/<timestamp>/; the script exits with
# the binary's status.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
run="$root/.scratch/cf-string/$(date +%Y%m%d-%H%M%S)"
cc=${CC:-clang}
resource=$($cc -print-resource-dir)

mkdir -p "$run"

$cc -std=c11 -O1 -g -Wall -Wextra -Werror -nostdinc -isystem "$resource/include" \
    -I"$root/Manifests/libSystem/include" \
    -I"$root/Manifests/CoreFoundation/include" \
    -I"$root/Docs/design/archive/c-prototype/Foundation-include" \
    -I"$root/Docs/design/archive/c-prototype/CoreGraphics-include" \
    -c "$root/Manifests/CoreFoundation/src/CFString.c" -o "$run/CFString.o"

$cc -std=c11 -O1 -g -Wall -Wextra -Werror -nostdinc -isystem "$resource/include" \
    -I"$root/Manifests/libSystem/include" \
    -I"$root/Manifests/CoreFoundation/include" \
    -I"$root/Docs/design/archive/c-prototype/Foundation-include" \
    -I"$root/Docs/design/archive/c-prototype/CoreGraphics-include" \
    -c "$root/Docs/design/archive/c-prototype/Foundation-src/NSString.c" -o "$run/NSString.o"

# Objective-C, no headers, no message sends: no objc_msgSend needed. The macOS
# runtime flag makes the literal the Darwin constant-string form on any host.
$cc -x objective-c -std=c11 -O1 -g -Wall -Wextra -Werror -fobjc-runtime=macosx-26.5 \
    -c "$here/literal.m" -o "$run/literal.o"

# The app compiles normally (stdio is allowed here) and links the objects.
$cc -std=c11 -O1 -g -Wall -Wextra -Werror \
    -I"$root/Manifests/libSystem/include" \
    -I"$root/Manifests/CoreFoundation/include" \
    -I"$root/Docs/design/archive/c-prototype/Foundation-include" \
    "$here/main.c" "$run/literal.o" "$run/CFString.o" "$run/NSString.o" \
    -o "$run/cf-string"

"$run/cf-string"
