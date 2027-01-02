#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The recipe of the component "fruit". Tools/src/fault names what it does wrong: the
# environment of the caller does not reach it.
set -euo pipefail

restore_only=0
while [ $# -gt 0 ]; do
    case $1 in
    --target) target=$2 ;;
    --key) key=$2 ;;
    --sdk) sdk=$2 ;;
    --out) out=$2 ;;
    --cache) cache=$2 ;;
    --restore-only)
        restore_only=1
        shift
        continue
        ;;
    *) exit 2 ;;
    esac
    shift 2
done
arch=${target%%-*}
while read -r line; do
    [[ $line == '#'* ]] || fault=$line
done <Tools/src/fault
echo "fruit.sh: $target $key"

[ -z "$(ls -A "$out")" ] || { echo "fruit.sh: --out is not empty"; exit 3; }
[ -z "${FRUIT_CALLER:-}" ] || { echo "fruit.sh: the caller's environment is here"; exit 3; }
[ "$TZ/$(umask)" = UTC/0022 ] || { echo "fruit.sh: TZ or umask is the caller's"; exit 3; }
! grep -q quarry VENDORS || { echo "fruit.sh: an undeclared pin is here"; exit 3; }
grep -q orchard VENDORS
[ -z "$(find "$sdk" -name '*.dylib')" ] || { echo "fruit.sh: a dylib is in the SDK"; exit 3; }
case $fault in
status) exit 4 ;;
undeclared) cat Tools/undeclared.txt ;;
esac

kept=$cache/fruit-$key
if [ ! -d "$kept" ]; then
    [ "$restore_only" = 0 ] || { echo "fruit.sh: $kept is missing"; exit 5; }
    echo "fruit.sh: building"
    work=$(mktemp -d)
    mkdir -p "$work/usr/lib/fruit" "$cache"
    flags=()
    [ "$fault" != absent ] || flags=(-DABSENT)
    for name in apple pear; do
        install=/usr/lib/fruit/lib$name.dylib
        [ "$fault" != name ] || install=/wrong/lib$name.dylib
        clang "--target=$target-macosx26.5" -isysroot "$sdk" "-DFRUIT=$name" "${flags[@]}" \
            -c Tools/src/fruit.c -o "$TMPDIR/$name.o"
        # Without -syslibroot the linker does not find what the stub re-exports.
        ld64.lld -arch "$arch" -platform_version macos 26.5 26.5 -syslibroot "$sdk" \
            -dylib -no_adhoc_codesign \
            -install_name "$install" "$TMPDIR/$name.o" "$sdk/usr/lib/libgrove.tbd" \
            -o "$work/usr/lib/fruit/lib$name.dylib"
    done
    [ "$fault" = missing ] || echo "$arch" >"$work/usr/lib/fruit/$arch.txt"
    [ "$fault" != extra ] || echo "$arch" >"$work/usr/lib/fruit/extra.txt"
    [ "$fault" != link ] || ln -s libapple.dylib "$work/usr/lib/fruit/libfig.dylib"
    mv "$work" "$kept"
fi
cp -R "$kept/." "$out"
