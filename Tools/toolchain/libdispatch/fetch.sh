#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Fetch swiftlang/swift-corelibs-libdispatch at the commit pinned in
# Tools/toolchain/libdispatch/_PROVENANCE into build/vendor/libdispatch,
# without the paths its `prune` list in VENDORS names. libdispatch carries no
# pruned paths today, but the list is read exactly as llvm/fetch.sh reads it,
# so a path that later gains GNU-family licence text is left out rather than
# downloaded (ADR-17). Tools/toolchain/fetch-pruned.sh does the work; a
# checkout that is not the pinned tree is refused, and --refetch fetches it
# anew. The source is never committed (SYSTEM-DESIGN.md S02: fetched tools live
# outside git).
#
# usage: fetch.sh [--refetch]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$SCRIPT_DIR/../../.." && pwd)"
PIN="$SCRIPT_DIR/_PROVENANCE"

if [ "${1:-}" != "" ] && [ "$1" != "--refetch" ]; then
    echo "usage: $0 [--refetch]" >&2
    exit 2
fi
REFETCH=0
[ "${1:-}" != "--refetch" ] || REFETCH=1

pin_line() {
    # pin_line <label>: read the value of a "* <label>: ..." line from _PROVENANCE
    local label=$1 line
    local prefix="* $label: "
    while IFS= read -r line; do
        case $line in
            "$prefix"*)
                printf '%s\n' "${line#"$prefix"}"
                return 0
                ;;
        esac
    done <"$PIN"
    return 0
}

URL="$(pin_line 'Upstream URL')"
TAG="$(pin_line 'Tag')"
COMMIT="$(pin_line 'Commit')"
for v in "$URL" "$TAG" "$COMMIT"; do
    if [ -z "$v" ]; then
        echo "error: Tools/toolchain/libdispatch/_PROVENANCE is missing a required line (Upstream URL/Tag/Commit)" >&2
        exit 1
    fi
done

# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"
vendors_read "$root/VENDORS"
if ! vendors_index_of libdispatch; then
    echo "error: VENDORS has no libdispatch entry to fetch" >&2
    exit 1
fi
mapfile -t prune < <(printf '%s' "${vendor_prunes[$vendors_i]}")
# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"
# shellcheck source=Tools/toolchain/fetch-pruned.sh
. "$root/Tools/toolchain/fetch-pruned.sh"

fetch_pruned libdispatch "$URL" "$TAG" "$COMMIT" "$root/build/vendor/libdispatch" "$REFETCH" "${prune[@]}"
