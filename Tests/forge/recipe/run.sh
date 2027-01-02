#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds a component of kind "libraries" and a library that links one of its own, for both
# architectures; then checks when the recipe runs again, and that forge refuses a recipe
# that fails or installs something other than its manifest says.
#
# forge test sets FORGE to the forge that runs this script. Each run copies its tree to a
# new directory under forge-tests/ in BUILD_DIR (default: the generated build/).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/forge-tests"
mkdir -p "$tests"
tree=$(mktemp -d "$tests/recipe.XXXXXX")
cp -R "$root/Tests/forge/recipe/." "$tree"

fail() {
    printf '%s\n' "${log:-}" >&2
    echo "recipe: $1" >&2
    exit 1
}
# build OUT TARGET: everything below "user"; "other" is staged beside it.
build() {
    BUILD_DIR="$tree/$1" "$FORGE" --root "$tree" build -t "$2" other user 2>&1
}
ran() { grep -q '^fruit.sh: ' <<<"$log"; }

built=0
for arch in x86_64 arm64; do
    log=$(build build "$arch-graphyx") || fail "$arch: forge build failed"
    ran || fail "$arch: the recipe did not run"
    out="$tree/build/$arch-graphyx"
    [ "$(cat "$out/sysroot/fruit/usr/lib/fruit/$arch.txt")" = "$arch" ] ||
        fail "$arch: the text file is not in the sysroot"
    log=$(llvm-objdump --macho --dylibs-used "$out/user/libuser.dylib")
    grep -q '/usr/lib/fruit/libapple.dylib ' <<<"$log" || fail "$arch: user does not load libapple"
    built=$((built + 1))
done

out="$tree/build/arm64-graphyx"
idle=0
reruns=0
again() {
    log=$(build build arm64-graphyx) || fail "$1: forge build failed"
    ran || fail "$1: the recipe did not run again"
    reruns=$((reruns + 1))
}
still() {
    log=$(build build arm64-graphyx) || fail "$1: forge build failed"
    grep -q '^ninja: no work to do' <<<"$log" || fail "$1: a second build ran again"
    idle=$((idle + 1))
}
still "nothing changed"
# The comment changes no byte of a library, so what links one is not linked again.
before=$(stat -c %y "$out/user/libuser.dylib")
echo '/* changed */' >>"$tree/Tools/src/fruit.c"
again "a changed input"
[ "$(stat -c %y "$out/user/libuser.dylib")" = "$before" ] || fail "an equal library was linked again"
echo '# changed' >>"$tree/Tools/fruit.sh"
again "a changed script"
echo '#define MORE 1' >>"$tree/foundation/base/include/base/value.h"
again "a changed header of a dependency"
still "after the changes"

refused=0
refuse() {
    if log=$(FRUIT_FAULT=$1 build "refused-$1" arm64-graphyx); then
        fail "$1: forge took it"
    fi
    grep -qF -- "$2" <<<"$log" || fail "$1: another error than '$2'"
    # ninja makes the directories of an edge before it runs it.
    [ -z "$(find "$tree/refused-$1/arm64-graphyx/fruit/root" -type f)" ] ||
        fail "$1: forge kept a file"
    refused=$((refused + 1))
}
refuse status 'failed with exit status: 4'
refuse missing 'not installed: usr/lib/fruit/arm64.txt'
refuse extra 'not in the manifest: usr/lib/fruit/extra.txt'
refuse name 'has the install name /wrong/libapple.dylib'
refuse link 'is not a regular file'

echo "recipe: $built targets built, $reruns reruns, $idle rebuilds idle, $refused refusals"
