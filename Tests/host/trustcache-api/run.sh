#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# S12 / WP1.11: the kernel build gets <TrustCache/API.h> and the runtime setup
# that implements part of it (bsd/kern/trustcache_runtime.c) from two patches in
# Manifests/xnu/patches, because Kernel/xnu is vendored and stays pristine
# (ADR-10). This applies both to a scratch tree (the second edits
# bsd/conf/files, copied in from Kernel/xnu) and compiles check.c against the
# header and with the runtime source, so a patch that stops applying, a header
# whose types drift or a runtime that breaks the contract all fail here.
#
# The run works in a new directory under forge-tests/ in BUILD_DIR (default:
# the generated build/) and deletes nothing (AGENTS.md).

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
work=${BUILD_DIR:-$root/build}/forge-tests
mkdir -p "$work"
dir=$(mktemp -d "$work/trustcache-api.XXXXXX")
patch_file=$root/Manifests/xnu/patches/trustcache-api/0001-add-trustcache-api-header.patch
runtime_patch=$root/Manifests/xnu/patches/trustcache-runtime/0001-add-the-trust-cache-runtime-setup-and-load-policy.patch

for name in trustcache-api trustcache-runtime; do
	grep -qx "$name" "$root/Manifests/xnu/patches/series" ||
		{ echo "error: Manifests/xnu/patches/series does not list $name" >&2; exit 1; }
done
mkdir -p "$dir/bsd/conf"
cp "$root/Kernel/xnu/bsd/conf/files" "$dir/bsd/conf/files"

# The kernel build applies the series with patchseries (Tools/forge/src/patch.rs does
# the same), so the test uses it too: a patch that stops applying fails here.
# The stage-1 tools are not on PATH unless the shell was opened through `forge
# shell`, so resolve them as the build does: explicit override, then PATH, then
# the newest staged buildtools (`forge bootstrap buildtools`).
patchseries=${PATCHSERIES:-}
if [ -z "$patchseries" ]; then
	patchseries=$(command -v patchseries || true)
fi
if [ -z "$patchseries" ]; then
	for candidate in "$root"/build/toolchain/buildtools-*/bin/patchseries; do
		[ -x "$candidate" ] && patchseries=$candidate
	done
fi
[ -n "$patchseries" ] ||
	{ echo "error: patchseries is neither on PATH nor under build/toolchain/buildtools-*/bin (stage-1 build tools: forge bootstrap buildtools)" >&2; exit 1; }
(cd "$dir" && "$patchseries" -p1 "$patch_file" && "$patchseries" -p1 "$runtime_patch")
grep -qx 'bsd/kern/trustcache_runtime.c  standard' "$dir/bsd/conf/files" ||
	{ echo "error: bsd/conf/files does not list bsd/kern/trustcache_runtime.c after the series entry trustcache-runtime" >&2; exit 1; }
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion -Wmissing-prototypes \
	-I"$dir/EXTERNAL_HEADERS" \
	-o "$dir/check" "$root/Tests/host/trustcache-api/check.c" "$dir/bsd/kern/trustcache_runtime.c"
"$dir/check"
