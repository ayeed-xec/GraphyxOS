#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# AES-GCM streaming against one call (Tests/host/libcc_kext_gcm_stream): every
# length from 0 to 300 blocks with four partial tails, every AAD length 0..100,
# two key sizes, both directions, and — on Darwin — a byte-for-byte comparison
# with Apple's CCCryptorGCM. Four legs: the host architecture natively and, on
# an arm64 host, x86_64 under Rosetta, each plain and with CC_NO_ACCEL=1. A leg
# the host cannot execute prints PARTIAL SKIP and is never counted as a pass.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_gcm_stream.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
cc=${CC:-clang}
host=$(uname -m)

. "$root/Tests/host/libcc_kext_units.sh"

units()
{
	for d in cpu misc modes digest mac rand; do
		find "$library/src/$d" -name '*.c' | sort
	done
	cc_accel_units "$library" "$1"
	cc_accel_modes_units "$library" "$1"
}

build()
{
	local arch=$1 out=$2 list target=""
	list=$(units "$arch")
	if [ "$(uname -s)" = Darwin ]; then
		target="-arch $arch"
	fi
	# shellcheck disable=SC2086
	"$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
		$target -I"$library/include" -I"$library/src/modes" \
		-o "$out" $list "$root/Tests/host/libcc_kext_gcm_stream/check.c"
}

runner()
{
	if [ "$1" = "$host" ]; then
		printf '%s' "$2"
	else
		printf 'arch -x86_64 %s' "$2"
	fi
}

legs=()
case $host in
arm64)
	legs=(arm64)
	if command -v arch >/dev/null 2>&1 && arch -x86_64 /usr/bin/true >/dev/null 2>&1; then
		legs+=(x86_64)
	else
		echo "libcc_kext_gcm_stream: PARTIAL SKIP x86_64: no Rosetta on this host" >&2
	fi
	;;
x86_64)
	legs=(x86_64)
	;;
*)
	echo "libcc_kext_gcm_stream: SKIP: this host is $host; the suite runs on arm64 and x86_64" >&2
	exit 0
	;;
esac

pass=0
fail=0
cases=0
compared=0
mismatched=0
legs_agree=1

for arch in "${legs[@]}"; do
	build "$arch" "$dir/check-$arch" || {
		echo "libcc_kext_gcm_stream: $arch build failed" >&2
		exit 1
	}
	for mode in plain noaccel; do
		if [ "$mode" = noaccel ]; then
			res=$(CC_NO_ACCEL=1 $(runner "$arch" "$dir/check-$arch") 2>&1)
		else
			res=$($(runner "$arch" "$dir/check-$arch") 2>&1)
		fi
		status=$?
		printf '%s\n' "$res" >"$dir/$arch-$mode.txt"
		printf '%-16s %s\n' "$arch $mode" "$(printf '%s\n' "$res" | grep '^libcc_kext_gcm_stream:')"
		p=""
		f=""
		c=""
		m=""
		while IFS= read -r line; do
			case $line in
			"libcc_kext_gcm_stream: "*" passed, "*" failed"*)
				p=${line#libcc_kext_gcm_stream: }
				p=${p%% *}
				f=${line#* passed, }
				f=${f%% *}
				;;
			"apple_gcm: "*" compared, "*" mismatched"*)
				c=${line#apple_gcm: }
				c=${c%% *}
				m=${line#* compared, }
				m=${m%% *}
				;;
			esac
		done <<<"$res"
		if [ "$cases" -eq 0 ]; then
			cases=${p:-0}
		elif [ "${p:-0}" -ne "$cases" ]; then
			legs_agree=0
		fi
		pass=$((pass + ${p:-0}))
		fail=$((fail + ${f:-0}))
		compared=$((compared + ${c:-0}))
		mismatched=$((mismatched + ${m:-0}))
		[ "$status" -eq 0 ] || fail=$((fail + 1))
	done
done

if [ "$compared" -gt 0 ]; then
	echo "libcc_kext_gcm_stream: apple_gcm $compared compared, $mismatched mismatched"
fi
[ "$legs_agree" -eq 1 ] || {
	echo "libcc_kext_gcm_stream: legs do not agree on the number of cases" >&2
	fail=$((fail + 1))
}
echo "libcc_kext_gcm_stream: $cases cases, $fail failed"
[ "$fail" -eq 0 ]
