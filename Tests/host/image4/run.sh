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

# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh;
# FUZZ_SECONDS runs it after the suite.
# seed <name> <choices> <xml> <der, as printf writes it>
seed() {
	{
		printf "\\x$2\\x$(printf '%02x' $((${#3} >> 8)))\\x$(printf '%02x' $((${#3} & 255)))"
		printf '%s' "$3"
		printf "$4"
	} >"$seeds/$1"
}
build_fuzz() {
	local jit=com.apple.security.cs.allow-jit
	local groups=com.apple.security.application-groups
	local head='<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict>' tail='</dict></plist>'
	clang -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wmissing-prototypes \
		-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined \
		-I"$kext/include" -o "$1" \
		"$kext/src/entitlements_xml.c" "$kext/src/entitlements_gate.c" \
		"$root/Tests/host/image4/fuzz.c"
	mkdir "$seeds"
	seed true 00 "$head<key>$jit</key><true/>$tail" \
		"\\x70\\x2b\\x02\\x01\\x01\\xb0\\x26\\x30\\x24\\x0c\\x1f$jit\\x01\\x01\\xff"
	seed array 00 "$head<key>$groups</key><array><string>a</string><integer>-2</integer></array>$tail" \
		"\\x70\\x36\\x02\\x01\\x01\\xb0\\x31\\x30\\x2f\\x0c\\x25$groups\\x30\\x06\\x0c\\x01a\\x02\\x01\\xfe"
	seed xml 02 "$head<key>$jit</key><false/><key>x</key><dict><key>y</key><data>AA==</data></dict>$tail" ""
}
if [ -n "${FUZZ_OUT:-}" ]; then
	seeds=$FUZZ_OUT/entitlements.seeds
	build_fuzz "$FUZZ_OUT/entitlements"
	echo "-max_len=4096 -timeout=10 -dict=$root/Tests/host/image4/fuzz.dict" >"$FUZZ_OUT/entitlements.flags"
	exit 0
fi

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
if [ "${FUZZ_SECONDS:-0}" -gt 0 ]; then
	seeds=$dir/seeds
	build_fuzz "$dir/fuzz"
	(cd "$dir" && ./fuzz -max_total_time="$FUZZ_SECONDS" -max_len=4096 -timeout=10 \
		-dict="$root/Tests/host/image4/fuzz.dict" -print_final_stats=1 seeds)
fi
