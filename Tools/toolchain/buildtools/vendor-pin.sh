#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Print the VENDORS pin of one fetched tree as three lines: upstream, tag and
# commit. The build-tools fetch and cache key read their pins through this
# script. (The LLVM pin is also written in Tools/toolchain/llvm/_PROVENANCE,
# which llvm/fetch.sh reads; `forge vendors check` checks that the two agree.)
# VENDORS is read by Tools/ci/vendors.sh, the one shell reader of it.
#
# usage: vendor-pin.sh <name>

set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <name>" >&2
    exit 2
fi

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
# shellcheck source=Tools/ci/vendors.sh
. "$ROOT/Tools/ci/vendors.sh"
vendors_read "$ROOT/VENDORS"

want=$1
vendors_index_of "$want" || {
    echo "error: no VENDORS entry named $want" >&2
    exit 1
}
i=$vendors_i
[ "${vendor_fetches[i]}" = true ] || vendors_die "VENDORS entry $want is not fetch = true"
if [ -z "${vendor_upstreams[i]}" ] || [ -z "${vendor_tags[i]}" ]; then
    vendors_die "VENDORS entry $want needs upstream and tag"
fi
[[ ${vendor_commits[i]} =~ ^[0-9a-f]{40}$ ]] ||
    vendors_die "VENDORS entry $want: commit '${vendor_commits[i]}' is not 40 hex digits"
printf '%s\n' "${vendor_upstreams[i]}" "${vendor_tags[i]}" "${vendor_commits[i]}"
