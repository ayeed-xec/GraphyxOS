#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# RSA of Kernel/libcc_kext against OpenSSL: see test.toml. Needs libcrypto of
# OpenSSL 3 (libssl-dev, or OPENSSL_PREFIX); without it the suite is skipped,
# and LIBCC_REQUIRE_TOOLCHAIN=1 makes a skip a failure.
#
# RSA_SEED chooses other keys and messages.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_rsa_openssl.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
. "$root/Tests/host/libcc_kext_units.sh"

openssl=(-lcrypto)
if [ -n "${OPENSSL_PREFIX:-}" ]; then
	openssl=(-I"$OPENSSL_PREFIX/include" -L"$OPENSSL_PREFIX/lib" -lcrypto)
fi

skip()
{
	echo "libcc_kext_rsa_openssl: PARTIAL SKIP $1" >&2
	[ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" != 1 ] || exit 1
}

# links <compiler> <flags>: whether that makes a program with libcrypto.
links()
{
	command -v "$1" >/dev/null 2>&1 &&
		printf '#include <openssl/evp.h>\nint main(void) { return EVP_sha1() == 0; }\n' |
		"$@" -x c -o "$dir/probe" - "${openssl[@]}" >/dev/null 2>&1
}

if ! links clang; then
	skip "no OpenSSL 3 libcrypto (install libssl-dev or set OPENSSL_PREFIX)"
	echo "libcc_kext_rsa_openssl: SKIP"
	exit 0
fi

# build <program> <compiler> <flags>
build()
{
	local out="$dir/$1" units=()
	shift
	while IFS= read -r line; do units+=("$line"); done < <(
		find "$library"/src/{ccn,digest,rand,rsa,der,asn1} -name '*.c' | sort
		cc_accel_units "$library"
	)
	"$@" -std=gnu11 -Wall -Wextra -Werror -Wshadow -I"$library/include" -o "$out" "${units[@]}" \
		"$library"/src/modes/aes_{core,dispatch,ni}.c "$library/src/mac/hmac.c" \
		"$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c" \
		"$root/Tests/host/libcc_kext_rsa_openssl/check.c" "${openssl[@]}"
}

build plain clang -O2 -Wconversion &
plain=$!
for asan in clang clang-18 none; do
	links "$asan" -fsanitize=address,undefined && break
done
if [ "$asan" != none ]; then
	build asan "$asan" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
else
	skip "ASan and UBSan: no compiler with their runtime"
fi
wait "$plain"

# lane <what> <command>...: the parts at the same time, and the sum of them.
parts=6
total=""
failed=0
lane()
{
	local what=$1 name=${1//[^A-Za-z]/_} pids=() sum=0 bad=0 part
	shift
	for ((part = 0; part < parts; part++)); do
		"$@" "$part" "$parts" "${RSA_SEED:-0}" >"$dir/$name.$part" 2>&1 &
		pids+=("$!")
	done
	for ((part = 0; part < parts; part++)); do
		if wait "${pids[$part]}" &&
			[[ $(tail -n 1 "$dir/$name.$part") =~ ^rsa:\ ([0-9]+)\ passed,\ 0\ failed$ ]]; then
			sum=$((sum + BASH_REMATCH[1]))
		else
			tail -n 20 "$dir/$name.$part" >&2
			bad=1
		fi
	done
	echo "$what: $sum"
	total=${total:-$sum}
	if [ "$bad" != 0 ] || [ "$sum" != "$total" ]; then
		failed=1
	fi
}

lane "accelerated" "$dir/plain"
lane "CC_NO_ACCEL=1" env CC_NO_ACCEL=1 "$dir/plain"
if [ "$asan" != none ]; then
	lane "ASan and UBSan" "$dir/asan"
fi
[ "$failed" = 0 ] || exit 1
echo "libcc_kext_rsa_openssl: $total passed, 0 failed in every lane"
