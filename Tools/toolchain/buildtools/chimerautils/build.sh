#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

set -euo pipefail

if [ "$#" -ne 3 ]; then
    echo "usage: BYACC=<byacc> $0 <src-dir> <out-dir> <obj-dir>" >&2
    exit 2
fi
src=$1
out=$2
obj=$3
for f in src.freebsd/sed/main.c src.freebsd/awk/main.c src.compat/err.c; do
    [ -f "$src/$f" ] || {
        echo "error: $src/$f is missing; fetch the tree first (fetch.sh)" >&2
        exit 1
    }
done
for f in "$out/sed" "$out/awk"; do
    [ ! -e "$f" ] || {
        echo "error: $f exists; build into a new directory" >&2
        exit 1
    }
done
mkdir -p "$out" "$obj"

printf '#include <features.h>\n#if !defined(__GLIBC__) || __GLIBC_PREREQ(2, 38)\n#define HAVE_STRLCPY 1\n#define HAVE_STRLCAT 1\n#endif\n#define HAVE_STRTOQ 1\n#define HAVE_RPMATCH 1\n#define HAVE_FTS_OPEN 1\n' >"$obj/config-compat.h"
CC=(clang -O2 -g0 -fuse-ld=lld -D_GNU_SOURCE "-ffile-prefix-map=$src=/chimerautils" "-ffile-prefix-map=$obj=/chimerautils-obj" -I"$obj" -I"$src/include")
compat=("$src"/src.compat/{err,strlfuncs,reallocf,strtonum}.c)

"${CC[@]}" -o "$out/sed" "$src"/src.freebsd/sed/{compile,main,misc,process}.c "${compat[@]}"

(cd "$obj" && "$BYACC" -d -H awkgram.tab.h -o awkgram.tab.c "$src/src.freebsd/awk/awkgram.y")
"${CC[@]}" -I"$obj" -o "$obj/maketab" "$src/src.freebsd/awk/maketab.c"
"$obj/maketab" "$obj/awkgram.tab.h" >"$obj/proctab.c"
"${CC[@]}" -I"$src/src.freebsd/awk" -o "$out/awk" \
    "$src"/src.freebsd/awk/{b,lex,lib,main,parse,run,tran}.c "$obj/awkgram.tab.c" "$obj/proctab.c" "${compat[@]}" -lm
