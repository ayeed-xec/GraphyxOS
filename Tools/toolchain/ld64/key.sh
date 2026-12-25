#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Print the cache key of the ld64 entry (Tools/toolchain/ld64.sh): a hash over
# every input that decides what gets built. That is the cctools-port and
# libdispatch pins and prune lists in VENDORS, the scripts that fetch and
# build the two trees (libdispatch is linked into ld64 statically, so its
# recipe is an input of this entry and has no entry of its own), and the host
# tools that do the building. A key that ignored the host compiler would hand
# back binaries built by a different one. The LLVM key (llvm/key.sh) reads
# none of these files, and this key reads none of LLVM's but the two shared
# helpers, so either component changes without rebuilding the other.
#
# usage: key.sh [<stage1-dir>]   (default: the directory above this script;
#                                 VENDORS is two directories above it)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
STAGE1_DIR=$(cd "${1:-$SCRIPT_DIR/..}" && pwd)

inputs=(ld64.sh fetch-pruned.sh host-tool.sh ld64/_PROVENANCE ld64/fetch.sh
    ld64/build.sh ld64/key.sh ld64/hash-tools.sh libdispatch/_PROVENANCE
    libdispatch/fetch.sh libdispatch/build.sh)
host_tools=(ninja clang clang++ ld.lld llvm-ar)

# shellcheck source=Tools/toolchain/host-tool.sh
. "$STAGE1_DIR/host-tool.sh"

# shellcheck source=Tools/ci/vendors.sh
. "$STAGE1_DIR/../ci/vendors.sh"
vendors_read "$STAGE1_DIR/../../VENDORS"

key=$(
    {
        (cd "$STAGE1_DIR" && sha256sum "${inputs[@]}")
        for name in cctools-port libdispatch; do
            vendors_index_of "$name" ||
                vendors_die "VENDORS has no $name entry"
            printf 'pin %s %s %s\n' "$name" "${vendor_tags[$vendors_i]}" \
                "${vendor_commits[$vendors_i]}"
            printf 'prune %s %s\n' "$name" "${vendor_prunes[$vendors_i]}"
        done
        # The first line of `clang --version` is the same on x86_64 and arm64
        # hosts; the machine tells the binaries apart.
        printf 'host %s %s\n' "$(uname -sm)" "$(clang -dumpmachine 2>/dev/null || echo none)"
        for tool in "${host_tools[@]}"; do
            host_tool "$tool"
        done
    } | sha256sum | cut -d' ' -f1
)
printf '%s\n' "$key"
