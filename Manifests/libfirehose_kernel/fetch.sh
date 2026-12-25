#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Fetch Apple's libdispatch at the apple-libdispatch pin of VENDORS into
# build/vendor/apple-libdispatch (Tools/toolchain/fetch-pruned.sh): the tree
# libfirehose_kernel is built from. The pin is checked against PROVENANCE.
#
# usage: fetch.sh [--refetch]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$SCRIPT_DIR/../.." && pwd)"
PIN="$SCRIPT_DIR/PROVENANCE"

if [ "${1:-}" != "" ] && [ "$1" != "--refetch" ]; then
    echo "usage: $0 [--refetch]" >&2
    exit 2
fi
REFETCH=0
[ "${1:-}" != "--refetch" ] || REFETCH=1

# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"
vendors_read "$root/VENDORS"
vendors_index_of apple-libdispatch || vendors_die "VENDORS has no apple-libdispatch entry"
url=${vendor_upstreams[$vendors_i]}
tag=${vendor_tags[$vendors_i]}
commit=${vendor_commits[$vendors_i]}
for want in "* Tag: $tag" "* Commit: $commit" "* Upstream URL: $url"; do
    grep -q -x -F -e "$want" "$PIN" || {
        echo "error: Manifests/libfirehose_kernel/PROVENANCE does not say '$want', as VENDORS does" >&2
        exit 1
    }
done
mapfile -t prune < <(printf '%s' "${vendor_prunes[$vendors_i]}")
# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"
# shellcheck source=Tools/toolchain/fetch-pruned.sh
. "$root/Tools/toolchain/fetch-pruned.sh"

fetch_pruned apple-libdispatch "$url" "$tag" "$commit" "$root/build/vendor/apple-libdispatch" \
    "$REFETCH" "${prune[@]}"
