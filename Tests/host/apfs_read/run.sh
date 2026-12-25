#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libapfs read parity against the corpus fixtures: every
# Tests/fixtures/apfs/*.raw.manifest.json is compared with its image
# (*.raw, or *.raw.gz decompressed into the build directory) by check.c.
# With no fixtures it exits 77, never a pass. With a manifest whose image is
# missing it checks the rest and exits 77 as a partial skip.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_read.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/apfs_read/check.c"

fixtures="$root/Tests/fixtures/apfs"
shopt -s nullglob
manifests=("$fixtures"/*.raw.manifest.json)
if [ ${#manifests[@]} -eq 0 ]; then
	echo "apfs_read: SKIP: no corpus fixtures"
	exit 77
fi

failed=0
missing=""
for m in "${manifests[@]}"; do
	raw=${m%.manifest.json}
	name=$(basename "$raw" .raw)
	if [ ! -f "$raw" ] && [ -f "$raw.gz" ]; then
		raw="$dir/$name.raw"
		gzip -dc "${m%.manifest.json}.gz" >"$raw"
	fi
	if [ ! -f "$raw" ]; then
		missing="$missing $name"
		continue
	fi
	if ! "$dir/check" "$m" "$raw"; then
		echo "apfs_read: $name: FAILED"
		failed=$((failed + 1))
	fi
done

if [ "$failed" -ne 0 ]; then
	echo "apfs_read: $failed fixture(s) failed"
	exit 1
fi
if [ -n "$missing" ]; then
	echo "apfs_read: PARTIAL SKIP image: no image for$missing"
	exit 77
fi
echo "apfs_read: all fixtures match"
