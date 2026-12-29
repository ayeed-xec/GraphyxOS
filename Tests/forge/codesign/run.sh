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

echo "codesign: $passed passed, $failed failed"
echo "codesign: work left in $dir"
[ "$failed" -eq 0 ]
