#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The names of CommonCrypto-600035 are each exported or recorded as missing, in
# Docs/spec/libcommonCrypto-exports.md. Then builds libcommonCrypto for x86_64 and
# arm64 and, for each, checks that libcommonCrypto.dylib:
#
#   1. has macOS's identity: LC_ID_DYLIB /usr/lib/system/libcommonCrypto.dylib,
#      current version 65535.0.0, compatibility version 1.0.0, umbrella System;
#   2. links libcorecrypto and no libcrypto of anyone else;
#   3. passes forge check-links;
#   4. exports exactly the names the record has as built;
#   5. exports none that the record has as missing.
#
# forge test sets FORGE to the forge that runs this script. Each run builds into a new
# directory under tests/ in BUILD_DIR and deletes nothing (AGENTS.md).

set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
record=$root/Docs/spec/libcommonCrypto-exports.md
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
tests=$(cd "$tests" && pwd -P)
out=$(mktemp -d "$tests/libcommonCrypto.XXXXXX")

passed=0
failed=0
check() {
    local what=$1
    shift
    if "$@" >"$out/check.log" 2>&1; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAIL: $what" >&2
        head -n 30 "$out/check.log" >&2
    fi
}

# recorded <heading>: the names between that heading and the next of its level.
recorded() {
    local line rest on=0
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
        "## $1") on=1 && continue ;;
        '## '*) on=0 ;;
        esac
        rest=$line
        while [ "$on" = 1 ] && [[ $rest =~ \`(_[A-Za-z0-9_]+)\`(.*)$ ]]; do
            printf '%s\n' "${BASH_REMATCH[1]}"
            rest=${BASH_REMATCH[2]}
        done
    done <"$record" | LC_ALL=C sort
}

# names <file>: a list for the linker, one name a line, without its comments.
names() { grep -oE '^_[A-Za-z0-9_]+' "$1" | LC_ALL=C sort; }

recorded Exports >"$out/built"
recorded Missing >"$out/missing"
summary="Total: $(($(wc -l <"$out/built") + $(wc -l <"$out/missing"))); built $(wc -l <"$out/built")"
LC_ALL=C sort "$out/built" "$out/missing" >"$out/recorded"
names "$root/Libraries/libcommonCrypto/exports.exp-in" >"$out/published"
names "$root/Manifests/libcommonCrypto/exports.txt" >"$out/linked"

check "the record's total" grep -qxF "$summary" "$record"
check "the record has each published name once" diff -u "$out/published" "$out/recorded"
check "the linker's list is what the record has as built" diff -u "$out/built" "$out/linked"

identity() {
    local headers id
    headers=$(llvm-objdump --macho --private-headers "$1")
    id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers")
    grep -q 'name /usr/lib/system/libcommonCrypto.dylib ' <<<"$id" &&
        grep -q 'current version 65535.0.0' <<<"$id" &&
        grep -q 'compatibility version 1.0.0' <<<"$id" &&
        grep -A3 'cmd LC_SUB_FRAMEWORK' <<<"$headers" | grep -q 'umbrella System '
}

links_corecrypto() {
    local loads
    loads=$(llvm-objdump --macho --private-headers "$1" | grep -A3 'cmd LC_LOAD_DYLIB')
    grep -q 'name /usr/lib/system/libcorecrypto.dylib ' <<<"$loads" &&
        [ "$(grep -c 'crypto' <<<"$loads")" = 1 ]
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libcommonCrypto \
        >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libcommonCrypto: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 5))
        continue
    fi
    dylib=$out/$arch-graphyx/libcommonCrypto/libcommonCrypto.dylib
    llvm-nm -gUj "$dylib" | LC_ALL=C sort -u >"$out/$arch.names"
    LC_ALL=C comm -12 "$out/$arch.names" "$out/missing" >"$out/$arch.pretended"
    check "$arch: identity" identity "$dylib"
    check "$arch: links libcorecrypto" links_corecrypto "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libcommonCrypto
    check "$arch: exports what the record has" diff -u "$out/built" "$out/$arch.names"
    check "$arch: exports nothing that is missing" test ! -s "$out/$arch.pretended"
done

echo "libcommonCrypto: $passed passed, $failed failed"
[ "$failed" = 0 ]
