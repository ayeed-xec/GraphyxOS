#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Test double for Tools/toolchain/llvm/build.sh. Tests/tools/run.sh copies it
# over build.sh in its scratch trees, so that stage1.sh's cache handling runs
# in seconds; no real build ever calls it. It installs a small executable for
# every file hash-tools.sh lists and one resource header, then records
# tools.sha256 with the hash-tools.sh beside it, as build.sh does.
# LLVM_DOUBLE_FLAVOR goes into every file, so a rebuild with another flavor
# behaves like a build that is not reproducible.
#
# usage: llvm-build-double.sh <src-dir> <install-dir> [<anything>...]

set -euo pipefail

install=$2
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
hash_tools=${LLVM_DOUBLE_HASH_TOOLS:-$here/hash-tools.sh}
mkdir -p "$install"
while IFS= read -r f; do
    case $f in
        */)
            mkdir -p "$install/$f"
            printf '/* stddef.h %s */\n' "${LLVM_DOUBLE_FLAVOR:-}" >"$install/${f}stddef.h"
            ;;
        *)
            mkdir -p "$(dirname "$install/$f")"
            printf '#!/bin/sh\n# %s %s\necho 21.1.6\n' "$f" "${LLVM_DOUBLE_FLAVOR:-}" >"$install/$f"
            chmod +x "$install/$f"
            ;;
    esac
done < <(bash "$hash_tools" --list)
bash "$hash_tools" "$install" >"$install/tools.sha256"
