#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Fetch one `fetch = true` tree from VENDORS into build/vendor/<name> at its
# pinned commit, without the paths its `prune` list names: copyleft files the
# build never uses, which are never downloaded (ADR-17, ADR-37). The tree is
# never committed; a checkout that is not the pinned, pruned tree is refused
# (--refetch fetches it anew). Tools/toolchain/fetch-pruned.sh does the work.
#
# usage: fetch.sh <name> [--refetch]

set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || { [ "$#" -eq 2 ] && [ "$2" != "--refetch" ]; }; then
    echo "usage: $0 <name> [--refetch]" >&2
    exit 2
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$SCRIPT_DIR/../../.." && pwd)"
NAME=$1
REFETCH=0
[ "${2:-}" != "--refetch" ] || REFETCH=1

mapfile -t pin < <(bash "$SCRIPT_DIR/vendor-pin.sh" "$NAME")
[ "${#pin[@]}" -eq 3 ] || exit 1

# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"
vendors_read "$root/VENDORS"
vendors_index_of "$NAME" || {
    echo "error: no VENDORS entry named $NAME" >&2
    exit 1
}
prune=()
while IFS= read -r line; do
    # vendors.sh keeps one path per line, with the trailing newline kept.
    [ -n "$line" ] || continue
    prune+=("$line")
done <<<"${vendor_prunes[vendors_i]}"
# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"
# shellcheck source=Tools/toolchain/fetch-pruned.sh
. "$root/Tools/toolchain/fetch-pruned.sh"

fetch_pruned "$NAME" "${pin[0]}" "${pin[1]}" "${pin[2]}" "$root/build/vendor/$NAME" "$REFETCH" "${prune[@]}"
