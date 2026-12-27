#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Fetch compiler-rt's builtins and the profile runtime at the llvm-project pin
# of VENDORS into build/vendor/compiler-rt-builtins: a blobless clone of that
# one commit with a sparse checkout of compiler-rt/lib/builtins,
# compiler-rt/lib/profile, compiler-rt/include/profile and the licence, so the
# rest of llvm-project is never downloaded.
#
# usage: fetch.sh [--refetch]
#
# An existing tree is checked (commit, sparse paths, no local change) and
# kept; --refetch fetches again and moves the old tree aside. Each fetch
# works in a new build/vendor-runs/ directory; nothing is deleted.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$SCRIPT_DIR/../../.." && pwd)"
dest="$root/build/vendor/compiler-rt-builtins"
# The .gitignore files above the builtins are checked out too: git status
# reads them, and would otherwise ask the (disabled) remote for each one on
# every check.
paths=(/compiler-rt/lib/builtins/ /compiler-rt/lib/profile/ /compiler-rt/include/profile/ /compiler-rt/LICENSE.TXT /.gitignore /compiler-rt/.gitignore)

if [ "${1:-}" != "" ] && [ "$1" != "--refetch" ]; then
    echo "usage: $0 [--refetch]" >&2
    exit 2
fi
REFETCH=0
[ "${1:-}" != "--refetch" ] || REFETCH=1

# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"
vendors_read "$root/VENDORS"
vendors_index_of llvm-project || vendors_die "VENDORS has no llvm-project entry"
url=${vendor_upstreams[$vendors_i]}
tag=${vendor_tags[$vendors_i]}
commit=${vendor_commits[$vendors_i]}
# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"
# shellcheck source=Tools/toolchain/fetch-pruned.sh
. "$root/Tools/toolchain/fetch-pruned.sh"

# check_tree <dir>: the pinned commit, exactly the sparse paths, unchanged.
check_tree() {
    local dir=$1 status=0
    if [ ! -d "$dir/.git" ] || [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" != "$commit" ]; then
        echo "error: ${dir#"$root"/} is not a checkout of $commit" >&2
        return 1
    fi
    if [ "$(git -C "$dir" sparse-checkout list)" != "$(printf '%s\n' "${paths[@]}")" ]; then
        echo "error: ${dir#"$root"/}: the sparse checkout is not the builtins, profile and the licence" >&2
        status=1
    fi
    if [ -n "$(git -C "$dir" status --porcelain --ignored)" ]; then
        echo "error: ${dir#"$root"/} differs from $commit:" >&2
        git -C "$dir" status --porcelain --ignored >&2
        status=1
    fi
    for f in compiler-rt/lib/builtins/udivti3.c compiler-rt/lib/builtins/int_lib.h \
        compiler-rt/lib/profile/InstrProfilingBuffer.c \
        compiler-rt/include/profile/InstrProfData.inc compiler-rt/LICENSE.TXT; do
        [ -f "$dir/$f" ] || {
            echo "error: ${dir#"$root"/}/$f is missing" >&2
            status=1
        }
    done
    licence_scan_tree "$dir" || {
        echo "error: ${dir#"$root"/} holds GNU-family licence text (ADR-17)" >&2
        status=1
    }
    return "$status"
}

if [ "$REFETCH" -eq 0 ] && [ -e "$dest" ]; then
    if check_tree "$dest"; then
        echo "fetch compiler-rt-builtins: already at ${commit:0:12}"
        exit 0
    fi
    echo "error: ${dest#"$root"/} is not the pinned tree; run with --refetch" >&2
    exit 1
fi

peeled=""
read -r _ peeled < <(ref_commit "$url" "$tag") || true
if [ "$peeled" != "$commit" ]; then
    echo "error: llvm-project ref $tag is ${peeled:-<missing>} upstream, the pin is $commit" >&2
    exit 1
fi

runs="$root/build/vendor-runs"
mkdir -p "$runs"
run=$(mktemp -d "$runs/compiler-rt-builtins.XXXXXX")
fresh=$run/tree
echo "fetch compiler-rt-builtins: $tag at ${commit:0:12} into ${fresh#"$root"/}"
git init -q "$fresh"
git -C "$fresh" remote add origin "$url"
git -C "$fresh" config remote.origin.promisor true
git -C "$fresh" config extensions.partialClone origin
git -C "$fresh" fetch -q --filter=blob:none --depth 1 origin "$commit"
printf '%s\n' "${paths[@]}" | git -C "$fresh" sparse-checkout set --no-cone --stdin
git -C "$fresh" checkout -q --detach "$commit"
# No later git command in the tree may reach the network for another blob.
git -C "$fresh" config remote.origin.url "$fetch_pruned_no_lazy"
check_tree "$fresh"
if [ -e "$dest" ]; then
    mv -T "$dest" "$run/replaced"
    echo "fetch compiler-rt-builtins: moved the previous ${dest#"$root"/} to ${run#"$root"/}/replaced"
fi
mkdir -p "$(dirname "$dest")"
mv -T "$fresh" "$dest"
echo "fetch compiler-rt-builtins: $tag at ${commit:0:12}"
