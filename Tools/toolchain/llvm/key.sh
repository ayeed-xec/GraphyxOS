#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Print the stage-1 cache key: a hash over every input that decides what gets
# built, the llvm-project prune list in VENDORS, and the host tools that do the
# building (build.sh compiles with the host clang, links with its lld and
# archives with its llvm-ar). A key that ignored the host compiler would hand
# back binaries built by a different one.
#
# usage: key.sh [<stage1-dir>]   (default: the directory above this script;
#                                 VENDORS is two directories above it)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
STAGE1_DIR=$(cd "${1:-$SCRIPT_DIR/..}" && pwd)

# Relative to the stage-1 directory. key.sh is listed because a change to how
# the key is computed changes what the key means.
inputs=(stage1.sh fetch-pruned.sh host-tool.sh llvm/_PROVENANCE llvm/fetch.sh llvm/build.sh
    llvm/host-triple.cmake llvm/hash-tools.sh llvm/key.sh)
host_tools=(cmake ninja clang clang++ ld.lld llvm-ar llvm-ranlib)

# shellcheck source=Tools/toolchain/host-tool.sh
. "$STAGE1_DIR/host-tool.sh"

# shellcheck source=Tools/ci/vendors.sh
. "$STAGE1_DIR/../ci/vendors.sh"
vendors_read "$STAGE1_DIR/../../VENDORS"
vendors_index_of llvm-project ||
    vendors_die "VENDORS has no llvm-project entry"

key=$(
    {
        (cd "$STAGE1_DIR" && sha256sum "${inputs[@]}")
        printf 'prune %s\n' "${vendor_prunes[$vendors_i]}"
        for tool in "${host_tools[@]}"; do
            host_tool "$tool"
        done
    } | sha256sum
)
printf '%s\n' "${key%% *}"
