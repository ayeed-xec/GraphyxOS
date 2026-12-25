#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# RSA signing in Kernel/libcc_kext: a generated RSA-2048 key signs fixed
# SHA-256 messages with RSASSA-PKCS1-v1_5 and RSASSA-PSS (MGF1, 32-byte salt),
# the signatures match OpenSSL byte for byte / verify through OpenSSL's
# dgst and pkeyutl, and corrupted signatures, digests, lengths and algorithms
# are rejected. Host-only: it compiles the RSA units and the digest core they
# call for this machine with the headers the kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_rsa_sign.XXXXXX")}
work="$dir/work"
mkdir -p "$work"

library="$root/Kernel/libcc_kext"
units=(
	"$library/src/rsa/bn.c"
	"$library/src/rsa/rsa.c"
	"$library/src/rsa/rsa_sign.c"
	"$library/src/digest/ccdigest.c"
	"$library/src/digest/sha1.c"
	"$library/src/digest/sha1_shani.c"
	"$library/src/digest/sha2.c"
	"$library/src/digest/sha2_shani.c"
	"$library/src/misc/cc_misc.c"
	"$library/src/cpu/probe.c"
)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")

# The PSS cross checks below drive `openssl pkeyutl -rawin`, which only
# OpenSSL 3 understands; macOS ships LibreSSL under that name, so look for a
# version 3 binary and tell the checker whether it found one.
openssl_bin=
for candidate in ${OPENSSL:-} openssl3 /opt/homebrew/opt/openssl@3/bin/openssl \
	/usr/local/opt/openssl@3/bin/openssl openssl; do
	if "$candidate" version 2>/dev/null | grep -q '^OpenSSL 3'; then
		openssl_bin=$candidate
		break
	fi
done
if [ -n "$openssl_bin" ]; then
	export OPENSSL=$openssl_bin OPENSSL_RAWIN=1
else
	export OPENSSL_RAWIN=0
fi
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_rsa_sign/check.c"
"$dir/check" "$work"
