#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# S12 / WP1.11: forge codesign writes an ad-hoc signature a reader can check.
# mkmacho writes a thin x86_64 Mach-O with headroom after its load commands; the
# cases sign it, verify it, tamper with it and feed it things that are not an
# unsigned Mach-O. forge test sets FORGE to the forge that runs this script.
#
# Every run works in a new directory under forge-tests/ in BUILD_DIR (default:
# the generated build/) and deletes nothing (AGENTS.md), so runs accumulate.

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
work=${BUILD_DIR:-$root/build}/forge-tests
mkdir -p "$work"
dir=$(mktemp -d "$work/codesign.XXXXXX")
mkmacho=$dir/mkmacho

passed=0
failed=0

ok() {
	passed=$((passed + 1))
}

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
	if out=$("$@" 2>&1); then bad "$name: accepted the input"; else ok; fi
}

expect_contains() {
	local name=$1
	local needle=$2
	case $out in
	*"$needle"*) ok ;;
	*) bad "$name: expected \"$needle\", got \"$out\"" ;;
	esac
}

# The fixture generator has to build before any case means anything.
if ! clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$mkmacho" \
	"$root/Tests/forge/codesign/mkmacho.c" >"$dir/clang.log" 2>&1; then
	echo "FAIL: mkmacho did not build: $(cat "$dir/clang.log")" >&2
	echo "codesign: 0 passed, 1 failed"
	exit 1
fi

expect_ok "fixture" "$mkmacho" "$dir/small" 0x1000
if [ "$(stat -c %s "$dir/small")" -eq 4096 ]; then
	ok
else
	bad "fixture is not 4096 bytes"
fi

expect_ok "sign" "$FORGE" codesign "$dir/small"
expect_contains "sign reports one page" "1 code page(s)"
expect_contains "an x86_64 image is hashed in 4 KiB pages" "of 4096 bytes"
expect_ok "verify" "$FORGE" codesign --verify "$dir/small"
expect_contains "verify names the identifier" 'identifier "small"'

expect_fail "sign --verify together is refused" "$FORGE" codesign --identifier org.graphyx.hello --verify "$dir/small"

expect_ok "fixture 2" "$mkmacho" "$dir/big" 0x9000
expect_ok "sign multi-page" "$FORGE" codesign --identifier org.graphyx.big "$dir/big"
expect_contains "sign reports nine pages" "9 code page(s)"
expect_ok "verify multi-page" "$FORGE" codesign --verify "$dir/big"
expect_contains "verify reports nine pages" "9 code page(s)"
expect_ok "cdhash" "$FORGE" codesign --cdhash "$dir/big"
cdhash=$out
if [[ $cdhash =~ ^[0-9a-f]{40}$ ]]; then ok; else bad "cdhash is not 40 hex digits: $cdhash"; fi
expect_ok "verify" "$FORGE" codesign --verify "$dir/big"
expect_contains "verify names the same cdhash" "cdhash $cdhash"
expect_fail "--cdhash with --verify is refused" "$FORGE" codesign --cdhash --verify "$dir/big"

expect_ok "tamper" "$mkmacho" tamper "$dir/big" 64
expect_fail "verify refuses a tampered page" "$FORGE" codesign --verify "$dir/big"
expect_contains "verify says the page does not match" "the file is tampered"
expect_fail "cdhash refuses a tampered file" "$FORGE" codesign --cdhash "$dir/big"

expect_fail "an ELF is refused" "$FORGE" codesign "$mkmacho"
expect_contains "the refusal names the format" "not a 64-bit Mach-O"
expect_fail "double signing is refused" "$FORGE" codesign "$dir/small"
expect_contains "the refusal names the existing signature" "already carries"
expect_fail "a missing file is refused" "$FORGE" codesign "$dir/absent"

expect_ok "fixture with entitlements" "$mkmacho" "$dir/ent" 0x1000
printf '<plist><dict><key>k</key><true/></dict></plist>' >"$dir/ent.plist"
expect_ok "sign with entitlements" "$FORGE" codesign --identifier org.graphyx.ent --entitlements "$dir/ent.plist" "$dir/ent"
expect_contains "sign reports the entitlements" "with entitlements"
expect_ok "verify entitled" "$FORGE" codesign --verify "$dir/ent"
expect_contains "verify reports the entitlements" "with entitlements"
expect_fail "--verify with --entitlements is refused" "$FORGE" codesign --verify --entitlements "$dir/ent.plist" "$dir/ent"
expect_fail "missing entitlements file is refused" "$FORGE" codesign --entitlements "$dir/absent.plist" "$dir/small"
ent_size=$(wc -c <"$dir/ent")
expect_ok "tamper entitlements" "$mkmacho" tamper "$dir/ent" "$((ent_size - 3))"
expect_fail "verify refuses altered entitlements" "$FORGE" codesign --verify "$dir/ent"
expect_contains "verify says the entitlements are altered" "entitlements"
expect_ok "fixture without entitlements" "$mkmacho" "$dir/plain" 0x1000
expect_ok "sign without entitlements" "$FORGE" codesign --identifier org.graphyx.plain "$dir/plain"
expect_ok "verify plain" "$FORGE" codesign --verify "$dir/plain"
case $out in
*"with entitlements"*) bad "verify claims a plain program carries entitlements: $out" ;;
*) ok ;;
esac
expect_ok "fixture for wrong hash" "$mkmacho" "$dir/wronghash" 0x1000
printf '<plist><dict><key>kk</key><true/></dict></plist>' >"$dir/wrong.plist"
expect_ok "sign for wrong-hash case" "$FORGE" codesign --entitlements "$dir/wrong.plist" "$dir/wronghash"
wh_size=$(wc -c <"$dir/wronghash")
expect_ok "swap entitlements for a same-length blob" "$mkmacho" tamper "$dir/wronghash" "$((wh_size - 16))"
expect_fail "verify refuses a same-length wrong-hash entitlements blob" "$FORGE" codesign --verify "$dir/wronghash"
expect_contains "wrong-hash refusal names the entitlements" "entitlements"

# The kernel reader (entitlements_xml.c) accepts these plist value kinds; a plist
# outside its bounds or with duplicate keys is refused; forge must agree.
expect_ok "fixture for all plist value kinds" "$mkmacho" "$dir/full" 0x1000
printf '%s' '<plist version="1.0"><dict><key>ok</key><true></true><key>arr</key><array/><key>dct</key><dict/><key>s</key><string/><key>d</key><data>AAEC+w==</data><key>t</key><string>fish &amp; chips</string><key>r</key><real>1.5</real><key>dt</key><date>2026-01-02T03:04:05Z</date><key>i</key><integer>-42</integer></dict></plist>' >"$dir/full.plist"
expect_ok "sign a plist with every valid value kind" "$FORGE" codesign --entitlements "$dir/full.plist" "$dir/full"
expect_ok "verify the signed plist" "$FORGE" codesign --verify "$dir/full"
expect_ok "fixture for refused plists" "$mkmacho" "$dir/bad" 0x1000
printf '<plist><dict><key>k</key><true/><key>k</key><false/></dict></plist>' >"$dir/dup.plist"
expect_fail "a duplicate key is refused" "$FORGE" codesign --entitlements "$dir/dup.plist" "$dir/bad"
expect_contains "the duplicate-key refusal names the plist" "entitlements"
printf '<dict><key>k</key><bogus/></dict>' >"$dir/bogus.plist"
expect_fail "an unknown element is refused" "$FORGE" codesign --entitlements "$dir/bogus.plist" "$dir/bad"
expect_contains "the unknown-element refusal names the plist" "entitlements"
printf '<dict><key>k</key><string>&nope;</string></dict>' >"$dir/entity.plist"
expect_fail "an unknown entity is refused" "$FORGE" codesign --entitlements "$dir/entity.plist" "$dir/bad"
printf '<dict><key>k</key><true' >"$dir/cut.plist"
expect_fail "a truncated plist is refused" "$FORGE" codesign --entitlements "$dir/cut.plist" "$dir/bad"
{ printf '<dict><key>k</key><string>'; head -c 16384 /dev/zero | tr '\0' x; printf '</string></dict>'; } >"$dir/big.plist"
expect_fail "a plist over 16 KiB is refused" "$FORGE" codesign --entitlements "$dir/big.plist" "$dir/bad"
expect_contains "the oversized refusal names the plist" "entitlements"

# The flags a program asks the kernel's policy for (ADR-798): the runtime flag
# in a v=0x20500 code directory, as xnu reads it (CS_SUPPORTSRUNTIME), and
# library validation. cd_field prints bytes of the code directory as hex.
cd_field() {
	local at
	at=$(LC_ALL=C grep -obUaP '\xfa\xde\x0c\x02' "$1" | head -n 1 | cut -d: -f1)
	od -An -tx1 -j"$((at + $2))" -N"$3" "$1" | tr -d ' \n'
}
expect_ok "fixture for the runtime flag" "$mkmacho" "$dir/runtime" 0x3000
expect_ok "fixture for the same program without it" "$mkmacho" "$dir/noruntime" 0x3000
expect_ok "sign with the runtime flag" "$FORGE" codesign --identifier org.graphyx.flags --runtime "$dir/runtime"
expect_ok "sign the same program without it" "$FORGE" codesign --identifier org.graphyx.flags "$dir/noruntime"
expect_ok "verify the runtime signature" "$FORGE" codesign --verify "$dir/runtime"
expect_contains "verify reports the runtime flag" ", runtime"
if [ "$(cd_field "$dir/runtime" 8 8)" = "0002050000010002" ]; then ok; else bad "runtime: version and flags are $(cd_field "$dir/runtime" 8 8), not v=0x20500 with CS_RUNTIME|CS_ADHOC"; fi
if [ "$(cd_field "$dir/runtime" 20 4)" = "00000060" ]; then ok; else bad "runtime: the identifier is not after a 96-byte header"; fi
if [ "$(cd_field "$dir/runtime" 88 4)" = "000a0e00" ]; then ok; else bad "runtime: the runtime version field is $(cd_field "$dir/runtime" 88 4)"; fi
if [ "$(cd_field "$dir/noruntime" 8 8)" = "0002010000000002" ]; then ok; else bad "plain: version and flags are $(cd_field "$dir/noruntime" 8 8), not v=0x20100 with CS_ADHOC"; fi
expect_ok "cdhash with the runtime flag" "$FORGE" codesign --cdhash "$dir/runtime"
runtime_cdhash=$out
expect_ok "cdhash without it" "$FORGE" codesign --cdhash "$dir/noruntime"
if [ "$runtime_cdhash" != "$out" ]; then ok; else bad "the runtime flag does not change the cdhash"; fi
expect_ok "tamper with a runtime program" "$mkmacho" tamper "$dir/runtime" 0x2010
expect_fail "verify refuses a tampered page of a runtime program" "$FORGE" codesign --verify "$dir/runtime"
expect_ok "fixture for library validation" "$mkmacho" "$dir/lv" 0x1000
expect_ok "sign with library validation" "$FORGE" codesign --library-validation "$dir/lv"
expect_ok "verify library validation" "$FORGE" codesign --verify "$dir/lv"
expect_contains "verify reports library validation" ", library validation"
if [ "$(cd_field "$dir/lv" 8 8)" = "0002010000002002" ]; then ok; else bad "library validation: version and flags are $(cd_field "$dir/lv" 8 8)"; fi
expect_ok "fixture for both flags and entitlements" "$mkmacho" "$dir/both" 0x1000
expect_ok "sign with both flags and entitlements" "$FORGE" codesign --runtime --library-validation --entitlements "$dir/ent.plist" "$dir/both"
expect_ok "verify both" "$FORGE" codesign --verify "$dir/both"
expect_contains "verify reports all three" ", with entitlements, runtime, library validation"
if [ "$(cd_field "$dir/both" 8 8)" = "0002050000012002" ]; then ok; else bad "both: version and flags are $(cd_field "$dir/both" 8 8)"; fi
expect_fail "--verify with --runtime is refused" "$FORGE" codesign --verify --runtime "$dir/lv"
expect_fail "--cdhash with --library-validation is refused" "$FORGE" codesign --cdhash --library-validation "$dir/lv"

# codesign(1) hashes 4 KiB pages for arm64 too, and xnu takes them there, so --cdhash names
# such a file; --verify holds our own files to the 16 KiB page. The fixture is an x86_64 file
# made arm64, with the hash of its first page renewed. x86_64 does not take 16 KiB pages.
poke() {
	printf '%b' "$3" | dd of="$1" bs=1 seek="$2" conv=notrunc status=none
}
expect_ok "fixture for 4 KiB pages on arm64" "$mkmacho" "$dir/arm4k" 0x3000
expect_ok "sign it in 4 KiB pages" "$FORGE" codesign --identifier org.graphyx.arm4k "$dir/arm4k"
poke "$dir/arm4k" 4 '\x0c'
expect_fail "cdhash refuses it with the old page hash" "$FORGE" codesign --cdhash "$dir/arm4k"
expect_contains "the refusal names the page" "page 0 does not match"
cd_at=$(LC_ALL=C grep -obUaP '\xfa\xde\x0c\x02' "$dir/arm4k" | head -n 1 | cut -d: -f1)
digest=$(head -c 4096 "$dir/arm4k" | sha256sum | cut -c1-64)
page_hash=''
for ((i = 0; i < 64; i += 2)); do page_hash+="\\x${digest:i:2}"; done
poke "$dir/arm4k" "$((cd_at + 0x$(cd_field "$dir/arm4k" 16 4)))" "$page_hash"
expect_ok "cdhash takes 4 KiB pages on arm64" "$FORGE" codesign --cdhash "$dir/arm4k"
expect_fail "verify refuses 4 KiB pages on arm64" "$FORGE" codesign --verify "$dir/arm4k"
expect_contains "verify names both sizes" "hashes 4096-byte pages, not this CPU's 16384"
poke "$dir/noruntime" "$(($(LC_ALL=C grep -obUaP '\xfa\xde\x0c\x02' "$dir/noruntime" | head -n 1 | cut -d: -f1) + 39))" '\x0e'
expect_fail "cdhash refuses 16 KiB pages on x86_64" "$FORGE" codesign --cdhash "$dir/noruntime"
expect_contains "cdhash names both sizes" "hashes 16384-byte pages, not this CPU's 4096"

echo "codesign: $passed passed, $failed failed"
echo "codesign: work left in $dir"
[ "$failed" -eq 0 ]
