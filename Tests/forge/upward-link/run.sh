#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libup depends on liblo, and liblo calls up() through an upward link to
# libup, so a link that drops the library fails. A build that succeeds must
# leave liblo with an LC_LOAD_UPWARD_DYLIB for libup's install name.
# ld64.lld drops -upward_library (GAP-66), so until forge links upward with
# Apple ld64 the build must stop at E-NOT-BUILT S02 rather than write a liblo
# without that load command; once an ld64 is on PATH that refusal is stale
# and the case fails.
#
# forge test sets FORGE to the forge that runs this script.
#
# Each run copies its tree to a new directory under forge-tests/ in BUILD_DIR
# (default: the generated build/) and deletes nothing (AGENTS.md), so runs
# accumulate there.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/forge-tests"
mkdir -p "$tests"
tree=$(mktemp -d "$tests/upward-link.XXXXXX")
cp -R "$root/Tests/forge/upward-link/." "$tree"

outcomes=()
for arch in x86_64 arm64; do
    code=0
    # The fixture's own build directory, whatever BUILD_DIR the caller has.
    out=$(BUILD_DIR="$tree/build" "$FORGE" --root "$tree" build -t "$arch-graphyx" libup 2>&1) || code=$?
    printf '%s\n' "$out"
    case $code in
    0)
        lib="$tree/build/$arch-graphyx/liblo/liblo.dylib"
        upward=$(llvm-objdump --macho --private-headers "$lib" | {
            cmd=""
            while read -r key value _; do
                case $key in
                cmd) cmd=$value ;;
                name) [ "$cmd" != LC_LOAD_UPWARD_DYLIB ] || printf '%s\n' "$value" ;;
                esac
            done
        })
        if [ "$upward" != /usr/lib/system/libup.dylib ]; then
            echo "upward-link: $arch-graphyx liblo has no LC_LOAD_UPWARD_DYLIB for libup (got: ${upward:-none})" >&2
            exit 1
        fi
        outcomes+=("$arch linked upward")
        ;;
    3)
        if ! grep -Eq '^error: E-NOT-BUILT S02: Apple ld64 .* is not built yet; liblo \(kind dylib\) links with it$' <<<"$out"; then
            echo "upward-link: $arch-graphyx stopped at E-NOT-BUILT for another reason" >&2
            exit 1
        fi
        if ld64=$(command -v ld64); then
            echo "upward-link: $arch-graphyx refused the upward link with $ld64 on PATH; close GAP-66" >&2
            exit 1
        fi
        if [ -e "$tree/build/$arch-graphyx/liblo/liblo.dylib" ]; then
            echo "upward-link: $arch-graphyx wrote liblo before refusing its upward link" >&2
            exit 1
        fi
        outcomes+=("$arch E-NOT-BUILT S02")
        ;;
    *)
        echo "upward-link: forge build -t $arch-graphyx libup exited $code" >&2
        exit 1
        ;;
    esac
done
echo "upward-link: ${outcomes[*]}"
echo "upward-link: checked on 2 targets"
