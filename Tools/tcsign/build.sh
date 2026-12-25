#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds Tools/tcsign, the build-time trust cache signer (ADR-165), from its own
# source and Image4's parser, SHA-512 and Ed25519 sources, with the clang
# first on PATH (the stage-1 LLVM in the gates).
#
#   Tools/tcsign/build.sh --out <new path>

set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
TREE=$(cd "$HERE/../.." && pwd)
OUT=""
while [[ $# -gt 0 ]]; do
	case $1 in
	--out)
		OUT=${2:-}
		shift 2
		;;
	*)
		echo "build.sh: unknown argument $1" >&2
		exit 2
		;;
	esac
done
[[ -n "$OUT" ]] || {
	echo "usage: Tools/tcsign/build.sh --out <new path>" >&2
	exit 2
}
[[ ! -e "$OUT" ]] || {
	echo "build.sh: $OUT exists; every build gets a new path" >&2
	exit 2
}
mkdir -p "$(dirname "$OUT")"
kext=$TREE/Kernel/Extensions/Image4
linker=()
case $(uname -s) in
Linux) linker=(-fuse-ld=lld) ;;
esac
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -Wmissing-prototypes \
	"${linker[@]}" -DED25519_ENABLE_SIGN -I"$kext/include" -o "$OUT" \
	"$kext/src/sha512.c" "$kext/src/ed25519.c" "$kext/src/trustcache.c" "$HERE/tcsign.c"
