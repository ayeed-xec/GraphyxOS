#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Every arm64 primitive the probe advertises must actually reach its backend.
# The check interposes on the backend entry points at link time (route.c), so
# a seam that quietly falls back to portable C is caught even though the
# digest it returns is correct. Run it again with CC_NO_ACCEL=1: the feature
# word must be empty and no backend may be called.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_routing.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
cc=${CC:-clang}

case "$(uname -m)" in
arm64 | aarch64) ;;
*)
	echo "libcc_kext_routing: SKIP: no arm64 hardware (uname -m is $(uname -m))"
	exit 0
	;;
esac

rename="-Dccsha1_compress_ce=cc_route_real_sha1"
rename="$rename -Dccsha256_compress_ce=cc_route_real_sha256"
rename="$rename -Dccsha512_compress_ce=cc_route_real_sha512"
rename="$rename -Dcckeccak_f1600_armv82=cc_route_real_keccak"
rename="$rename -Dccghash_pmull_blocks=cc_route_real_ghash"
rename="$rename -Dccchacha20_crypt_neon=cc_route_real_chacha"
rename="$rename -Dccchacha20_blocks4_neon=cc_route_real_chacha_blocks4"
rename="$rename -Dccpoly1305_update_neon=cc_route_real_poly1305"
rename="$rename -Dccaes_armv8_impl=cc_route_real_aes"

flags="-std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion"
incs="-I$library/include -I$library/src/cpu -I$library/src/modes -I$library/src"

objects=
for f in $(find "$library/src" -name '*.c' | sort); do
	o="$dir/$(echo "${f#"$library/src/"}" | tr '/' '_').o"
	case "$f" in
	*/arch/arm64/*) "$cc" $flags $incs $rename -c "$f" -o "$o" ;;
	*) "$cc" $flags $incs -c "$f" -o "$o" ;;
	esac
	objects="$objects $o"
done

# shellcheck disable=SC2086
"$cc" $flags $incs -o "$dir/check" $objects \
	"$(dirname "${BASH_SOURCE[0]}")/route.c" \
	"$(dirname "${BASH_SOURCE[0]}")/check.c"

"$dir/check"
