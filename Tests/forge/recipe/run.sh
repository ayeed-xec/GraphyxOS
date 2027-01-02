#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds a component of kind "upstream" and a library that links one of its own, for both
# architectures. Then checks when the recipe runs again, what it can see, and that forge
# refuses a recipe that fails or installs something other than its manifest says.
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
    BUILD_DIR="$tree/$1" FRUIT_CALLER=1 TZ=Asia/Kolkata \
        "$FORGE" --root "$tree" build -t "$2" other user 2>&1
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
# quiet WHY: a build that has work to do, and none of it is the recipe.
quiet() {
    log=$(build build arm64-graphyx) || fail "$1: forge build failed"
    ! ran || fail "$1: the recipe ran again"
    ! grep -q '^ninja: no work to do' <<<"$log" || fail "$1: nothing was built"
    quiet=$((quiet + 1))
}
quiet=0
still "nothing changed"

# The comment changes no byte of a library, so what links one is not linked again.
before=$(stat -c %y "$out/user/libuser.dylib")
echo '/* changed */' >>"$tree/Tools/src/fruit.c"
again "a changed input"
grep -q '^fruit.sh: building' <<<"$log" || fail "a changed input: the key is the old one"
[ "$(stat -c %y "$out/user/libuser.dylib")" = "$before" ] || fail "an equal library was linked again"
echo '# changed' >>"$tree/Tools/fruit.sh"
again "a changed script"
echo '#define MORE 1' >>"$tree/foundation/base/include/base/value.h"
again "a changed header of a dependency"

# The code of a dependency is none of the recipe's business; its exports are.
seed=$(<"$tree/foundation/seed/seed.c")
stub="$out/interface/seed/usr/lib/libseed.dylib.tbd"
library="$out/seed/libseed.dylib"
old_stub=$(<"$stub")
old_library=$(sha256sum <"$library")
printf '%s\n' "${seed/return 3/return 4}" >"$tree/foundation/seed/seed.c"
quiet "changed code of a dependency"
[ "$(sha256sum <"$library")" != "$old_library" ] || fail "the changed code built the same library"
[ "$(<"$stub")" = "$old_stub" ] || fail "the stub shows more than the interface"
printf 'int sprout(void);\nint sprout(void)\n{\n    return 5;\n}\n' >>"$tree/foundation/seed/seed.c"
again "a new export of a dependency"

# Another pin makes the recipe run, because VENDORS changed, but its key is the same.
pins=$(<"$tree/VENDORS")
printf '%s\n' "${pins/2222222222/3333333333}" >"$tree/VENDORS"
again "another pin"
! grep -q '^fruit.sh: building' <<<"$log" || fail "another pin: the key changed"
still "after the changes"

# The same interface gives the same key in another directory.
key_of() {
    local word
    while read -r _ _ word key; do
        [ "$word" != key ] || break
    done < <(grep '^recipe: fruit: key ' <<<"$log")
    [ "${#key}" = 64 ] || fail "no key was printed"
}
log=$(build elsewhere/and/deeper arm64-graphyx) || fail "another directory: forge build failed"
key_of
there=$key
log=$(build third arm64-graphyx) || fail "a third directory: forge build failed"
key_of
[ "$key" = "$there" ] || fail "the key depends on the build directory"
cmp "$tree/third/arm64-graphyx/interface/seed/usr/lib/libseed.dylib.tbd" "$stub" >&2 ||
    fail "the stub depends on the build directory"

refused=0
refuse() {
    echo "$1" >"$tree/Tools/src/fault"
    if log=$(build "refused-$1" arm64-graphyx); then
        fail "$1: forge took it"
    fi
    grep -qF -- "$2" <<<"$log" || fail "$1: another error than '$2'"
    # ninja makes the directories of an edge before it runs it.
    [ -z "$(find "$tree/refused-$1/arm64-graphyx/fruit/root" -type f)" ] ||
        fail "$1: forge kept a file"
    refused=$((refused + 1))
}
refuse status 'failed with exit status: 4'
refuse undeclared 'Tools/undeclared.txt: No such file or directory'
refuse absent 'undefined symbol: _absent'
refuse missing 'not installed: usr/lib/fruit/arm64.txt'
refuse extra 'not in the manifest: usr/lib/fruit/extra.txt'
refuse name 'has the install name /wrong/libapple.dylib'
refuse link 'is not a regular file'
FORGE_RECIPE_MODE=restore-only refuse restore 'is missing'
FORGE_RECIPE_MODE=again refuse mode 'FORGE_RECIPE_MODE must be restore-only or verify'
ln -s ../undeclared.txt "$tree/Tools/src/out"
refuse outside 'the link Tools/src/out leads out of what the manifest declares'

echo "recipe: $built targets built, $reruns reruns, $quiet without it, $idle rebuilds idle, $refused refusals"
