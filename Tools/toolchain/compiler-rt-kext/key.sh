#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Print the cache key of the kernel builtins: the hash of this component's
# scripts, the llvm-project pin of VENDORS, and the identity of the compiler
# and binary tools that build it. The archive holds Mach-O objects for fixed
# targets, so the build host is not part of the key; the compiler is.
#
# usage: key.sh [<stage1-dir>]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
STAGE1_DIR=$(cd "${1:-$SCRIPT_DIR/..}" && pwd)

inputs=(compiler-rt-kext.sh fetch-pruned.sh host-tool.sh compiler-rt-kext/_PROVENANCE
    compiler-rt-kext/fetch.sh compiler-rt-kext/build.sh compiler-rt-kext/key.sh)
host_tools=(ninja clang llvm-ar llvm-lipo)

# shellcheck source=Tools/toolchain/host-tool.sh
. "$STAGE1_DIR/host-tool.sh"

# shellcheck source=Tools/ci/vendors.sh
. "$STAGE1_DIR/../ci/vendors.sh"
vendors_read "$STAGE1_DIR/../../VENDORS"
vendors_index_of llvm-project || vendors_die "VENDORS has no llvm-project entry"

key=$(
    {
        (cd "$STAGE1_DIR" && sha256sum "${inputs[@]}")
        printf 'pin %s %s\n' "${vendor_tags[$vendors_i]}" "${vendor_commits[$vendors_i]}"
        for tool in "${host_tools[@]}"; do
            host_tool "$tool"
        done
    } | sha256sum | cut -d' ' -f1
)
printf '%s\n' "$key"
