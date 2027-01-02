#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host checks for the GRAPHYX trust cache format and its Ed25519 verification:
# valid signed images, RFC 8032 vectors, and every refusal path.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/image4.XXXXXX")}
mkdir -p "$dir"

kext="$root/Kernel/Extensions/Image4"
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion -Wmissing-prototypes \
	-DED25519_ENABLE_SIGN \
	-fsanitize=address,undefined -fno-omit-frame-pointer \
	-I"$kext/include" -I"$root/Kernel/xnu/osfmk" \
	-o "$dir/check" \
	"$kext/src/sha512.c" "$kext/src/ed25519.c" "$kext/src/trustcache.c" \
	"$kext/src/entitlements_xml.c" "$kext/src/dyld_policy.c" "$kext/src/signature_policy.c" \
	"$kext/src/entitlements_gate.c" \
	"$root/Tests/host/image4/check.c"
"$dir/check"
