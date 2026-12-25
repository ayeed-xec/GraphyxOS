#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Differential check of the libapfs decmpfs decoders. zlib streams come from
# the system zlib; LZFSE and LZVN streams come from libcompression, which only
# macOS has, so elsewhere those cases are skipped and the run exits 77.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_codec.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
libs=()
defs=()
if printf '#include <zlib.h>\n' | clang -E -x c - >/dev/null 2>&1; then
	libs+=(-lz)
	defs+=(-DAPFS_CODEC_ZLIB)
fi
if [ "$(uname -s)" = Darwin ]; then
	libs+=(-lcompression)
fi
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	${defs[@]+"${defs[@]}"} \
	"${units[@]}" "$root/Tests/host/apfs_codec/check.c" ${libs[@]+"${libs[@]}"}
"$dir/check"
