#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Print the cache key of the stage-1 build tools: a hash over every file that
# decides what build.sh produces, the byacc, bmake and unifdef pins, and the
# host compiler that builds them. The two keys share only the fetch and
# host-tool helpers (Tools/toolchain/fetch-pruned.sh, host-tool.sh), so a
# change to these tools never moves the LLVM key and an LLVM change never
# rebuilds these. The key records the clang and ld.lld that build them (in CI
# stage-1 ones) as llvm/key.sh records its host tools: the version line, the
# bytes of the program and of every shared object it loads. Every stage-1
# LLVM build reports the same "clang version 21.1.6", so a version line alone
# would hand back tools built by a different compiler.
#
# usage: key.sh

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

cd "$ROOT"

# shellcheck source=Tools/toolchain/host-tool.sh
. "$SCRIPT_DIR/../host-tool.sh"

# Whole directories, so a new patch or header cannot slip past the key. The
# glob lists each directory's files in byte order, the order the key is taken
# in; symbolic links are left out, as they are not inputs.
inputs=()
export LC_ALL=C
shopt -s globstar nullglob dotglob
for path in Tools/toolchain/buildtools/** Tools/toolchain/buildtools.sh \
    Tools/toolchain/fetch-pruned.sh Tools/toolchain/host-tool.sh \
    Manifests/mig/build.sh Manifests/mig/PROVENANCE Manifests/mig/patchseries.c \
    Manifests/mig/patches/** Manifests/mig/scanner/** Manifests/mig/include/** Tools/mig/** \
    Tools/forge/deployment-version Boot/mkfat/mkfat.c Boot/elf2pe/elf2pe.c; do
    if [ -f "$path" ] && [ ! -L "$path" ]; then
        inputs+=("$path")
    fi
done

{
    sha256sum "${inputs[@]}"
    bash "$SCRIPT_DIR/vendor-pin.sh" byacc
    bash "$SCRIPT_DIR/vendor-pin.sh" unifdef
    bash "$SCRIPT_DIR/vendor-pin.sh" bmake
    bash "$SCRIPT_DIR/vendor-pin.sh" chimerautils
    # The first line of `clang --version` is the same on x86_64 and arm64
    # hosts; the target triple and machine tell the binaries apart.
    printf 'host %s %s\n' "$(uname -sm)" "$(clang -dumpmachine 2>/dev/null || echo none)"
    for tool in clang ld.lld; do
        host_tool "$tool"
    done
} | sha256sum | {
    read -r key _
    printf '%s\n' "$key"
}
