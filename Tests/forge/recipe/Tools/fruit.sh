#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The recipe of the component "fruit". FRUIT_FAULT names what it does wrong.
set -euo pipefail

while [ $# -gt 0 ]; do
    case $1 in
    --target) target=$2 ;;
    --sdk) sdk=$2 ;;
    --out) out=$2 ;;
    *) exit 2 ;;
    esac
    shift 2
done
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
arch=${target%%-*}
echo "fruit.sh: $target"
[ -z "$(ls -A "$out")" ] || exit 3
[ "${FRUIT_FAULT:-}" != status ] || exit 4
mkdir -p "$out/usr/lib/fruit"
for name in apple pear; do
    install=/usr/lib/fruit/lib$name.dylib
    [ "${FRUIT_FAULT:-}" != name ] || install=/wrong/lib$name.dylib
    object=$(dirname "$out")/$name.o
    clang "--target=$target-macosx26.5" -isysroot "$sdk" "-DFRUIT=$name" \
        -c "$here/src/fruit.c" -o "$object"
    ld64.lld -arch "$arch" -platform_version macos 26.5 26.5 -dylib -no_adhoc_codesign \
        -install_name "$install" "$object" -o "$out/usr/lib/fruit/lib$name.dylib"
done
[ "${FRUIT_FAULT:-}" = missing ] || echo "$arch" >"$out/usr/lib/fruit/$arch.txt"
[ "${FRUIT_FAULT:-}" != extra ] || echo "$arch" >"$out/usr/lib/fruit/extra.txt"
[ "${FRUIT_FAULT:-}" != link ] || ln -s libapple.dylib "$out/usr/lib/fruit/libfig.dylib"
