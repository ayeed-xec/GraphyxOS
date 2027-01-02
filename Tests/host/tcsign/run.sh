#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/tcsign, the build-time trust cache signer (ADR-165): an image it signs
# with a build key verifies under that key's header and nowhere else, and a
# flipped byte, a reused output path, a malformed cdhash and a seed that is not
# the production key's are all refused; a refused run leaves no file, and the
# signer leaves nothing of the key on its stack.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/tcsign.XXXXXX")}
mkdir -p "$dir"
work=$(mktemp -d "$dir/run.XXXXXX")

passed=0
failed=0
ok() { passed=$((passed + 1)); }
bad() {
	echo "FAIL: $1" >&2
	failed=$((failed + 1))
}
out=''
expect_ok() {
	local name=$1
	shift
	if out=$("$@" 2>&1); then ok; else bad "$name: exited non-zero: $out"; fi
}
expect_fail() {
	local name=$1
	shift
	if out=$("$@" 2>&1); then bad "$name: accepted it: $out"; else ok; fi
}
expect_contains() {
	case $out in
	*"$2"*) ok ;;
	*) bad "$1: output lacks '$2': $out" ;;
	esac
}

tcsign=$work/tcsign
expect_ok "build tcsign" bash "$root/Tools/tcsign/build.sh" --out "$tcsign"
a=00112233445566778899aabbccddeeff00112233
b=ffeeddccbbaa99887766554433221100ffeeddcc
mkdir "$work/key" "$work/key2"
expect_ok "sign with a build key" "$tcsign" build --out "$work/tc.img" \
	--key-header "$work/key/tc_build_key.h" --cdhash "$a" --cdhash "$b"
expect_contains "the image names its entries and key id" "2 entries, 192 bytes, key id 2"
expect_ok "verify under its key" "$tcsign" verify "$work/tc.img" --key-header "$work/key/tc_build_key.h"
expect_fail "refused without the build key" "$tcsign" verify "$work/tc.img"
expect_contains "the refusal names the key id" "unknown key id"
expect_ok "sign again" "$tcsign" build --out "$work/tc2.img" \
	--key-header "$work/key2/tc_build_key.h" --cdhash "$a"
expect_fail "another build's key is refused" "$tcsign" verify "$work/tc.img" --key-header "$work/key2/tc_build_key.h"
expect_contains "the refusal is the signature" "bad signature"

cp "$work/tc.img" "$work/tampered.img"
printf '\001' | dd of="$work/tampered.img" bs=1 seek=84 conv=notrunc status=none
expect_fail "a flipped entry byte is refused" "$tcsign" verify "$work/tampered.img" --key-header "$work/key/tc_build_key.h"
expect_contains "the flipped byte fails the signature" "bad signature"
cp "$work/tc.img" "$work/long.img"
printf '\000' >>"$work/long.img"
expect_fail "trailing bytes are refused" "$tcsign" verify "$work/long.img" --key-header "$work/key/tc_build_key.h"

expect_fail "an existing output is not overwritten" "$tcsign" build --out "$work/tc.img" \
	--key-header "$work/key/other.h" --cdhash "$a"
if [[ -e $work/key/other.h ]]; then bad "a key header was left without its image"; else ok; fi
expect_fail "an existing key header is not overwritten" "$tcsign" build --out "$work/tc3.img" \
	--key-header "$work/key/tc_build_key.h" --cdhash "$a"
if [[ -e $work/tc3.img ]]; then bad "an image was left without its key header"; else ok; fi
expect_fail "a short cdhash is refused" "$tcsign" build --out "$work/tc4.img" \
	--key-header "$work/key/k4.h" --cdhash 0011
expect_fail "a repeated cdhash is refused" "$tcsign" build --out "$work/tc5.img" \
	--key-header "$work/key/k5.h" --cdhash "$a" --cdhash "$a"
printf '%064d\n' 7 >"$work/seed.hex"
expect_fail "a seed that is not the production key's is refused" "$tcsign" build --out "$work/tc6.img" \
	--seed "$work/seed.hex" --cdhash "$a"
expect_contains "the refusal says so" "not the production key"
expect_fail "build needs one key source" "$tcsign" build --out "$work/tc7.img" --cdhash "$a"

# An entry is system code (--cdhash, flag 1 in byte 21) or a trusted program that
# is not (--user-cdhash, flag 0); the entries start at byte 64, 32 bytes each.
mkdir -p "$work/key8" "$work/key9"
expect_ok "build with both kinds of entry" "$tcsign" build --out "$work/tc8.img" \
	--key-header "$work/key8/tc_build_key.h" --cdhash "$a" --user-cdhash "$b"
expect_ok "verify both kinds" "$tcsign" verify "$work/tc8.img" --key-header "$work/key8/tc_build_key.h"
if [ "$(od -An -tu1 -j85 -N1 "$work/tc8.img" | tr -d ' ')" = 1 ] &&
	[ "$(od -An -tu1 -j117 -N1 "$work/tc8.img" | tr -d ' ')" = 0 ]; then
	ok
else
	bad "the entries' flags are not 1 (system) and 0 (user)"
fi
expect_fail "one cdhash as both kinds is refused" "$tcsign" build --out "$work/tc9.img" \
	--key-header "$work/key9/tc_build_key.h" --cdhash "$a" --user-cdhash "$a"

# The signer leaves nothing of the key on its stack, at the tool's own
# optimisation level and without any: see wipe.c.
kext=$root/Kernel/Extensions/Image4
for level in -O2 -O0; do
	expect_ok "build the stack search at $level" clang -std=gnu11 "$level" -Wall -Wextra -Werror \
		-DED25519_ENABLE_SIGN -I"$kext/include" -o "$work/wipe$level" \
		"$kext/src/sha512.c" "$kext/src/ed25519.c" "$root/Tests/host/tcsign/wipe.c"
	expect_ok "no key bytes on the stack at $level" "$work/wipe$level"
done

echo "tcsign: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
