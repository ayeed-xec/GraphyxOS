#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build the host tools xnu's build runs and Apple ships only for macOS:
# setsegname, kextsymboltool, installfile, newvers and plutil (src/). The
# clang and lld on PATH compile them; each is one compile-and-link command.
#
# usage: build.sh <bin-dir>
#
# <bin-dir> receives the five programs. It may exist and hold other tools (the
# stage-1 build tools install theirs beside these), but none of these five:
# nothing here writes over a file (AGENTS.md).

set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <bin-dir>" >&2
    exit 2
fi

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/src"
PROGRAMS=(setsegname kextsymboltool installfile newvers plutil)

for tool in clang ld.lld; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: $tool is required to build the xnu setup tools" >&2
        exit 1
    }
done
mkdir -p "$1"
OUT="$(cd "$1" && pwd -P)"
for program in "${PROGRAMS[@]}"; do
    if [ -e "$OUT/$program" ]; then
        echo "error: $OUT/$program exists; build into a directory without it" >&2
        exit 1
    fi
done

# -g0, the prefix map and no build id keep the checkout path and the link
# time out of the programs, so a rebuild elsewhere gives the same bytes.
CC=(clang -O2 -g0 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Wvla -Werror
    "-ffile-prefix-map=$SRC=/xnu-setup" -fuse-ld=lld "-Wl,--build-id=none")

"${CC[@]}" -o "$OUT/setsegname" "$SRC/setsegname.c"
"${CC[@]}" -o "$OUT/kextsymboltool" "$SRC/kextsymboltool.c" "$SRC/sha256.c"
"${CC[@]}" -o "$OUT/installfile" "$SRC/installfile.c"
"${CC[@]}" -o "$OUT/newvers" "$SRC/newvers.c"
"${CC[@]}" -o "$OUT/plutil" "$SRC/plutil.c" "$SRC/plist.c" "$SRC/plist_xml.c" \
    "$SRC/plist_binary.c" -lm

echo "xnu-setup: ${#PROGRAMS[@]} programs -> $OUT"
