#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libapfs phase 0 core: Fletcher-64, name hash probes, container open
# rejection and, when hdiutil is present, a read of a freshly made APFS image.
# Without an image it exits 77, which forge test counts as skipped.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_core.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/apfs_core/check.c"
# Copy-on-write B-tree updates against an in-memory disk with a random model.
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/btree_write" \
	"${units[@]}" "$root/Tests/host/apfs_core/btree_write.c"
"$dir/btree_write"
# Space manager core and free queues against a model, full accounting per checkpoint.
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/spaceman_model" \
	"${units[@]}" "$root/Tests/host/apfs_core/spaceman_model.c"
"$dir/spaceman_model"
# Container transactions and checkpoints against a copy of the macOS fixture.
mkdir -p "$dir/txn"
gzip -dc "$root/Tests/fixtures/apfs/plain.raw.gz" >"$dir/txn/plain.raw"
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/txn_checkpoint" \
	"${units[@]}" "$root/Tests/host/apfs_core/txn_checkpoint.c"
"$dir/txn_checkpoint" "$dir/txn/plain.raw"

image=""
if command -v hdiutil >/dev/null 2>&1; then
	src="$dir/src"
	mkdir -p "$src/sub"
	printf 'hello apfs core\n' >"$src/hello.txt"
	printf 'nested\n' >"$src/sub/nested.txt"
	if hdiutil create -quiet -volname apfstest -srcfolder "$src" -fs APFS -layout NONE -ov \
		-size 16m -format UDRW -o "$dir/apfs_test.dmg" >/dev/null 2>&1; then
		if [ -f "$dir/apfs_test.dmg" ]; then
			image="$dir/apfs_test.dmg"
		fi
	fi
fi

if [ -n "$image" ]; then
	"$dir/check" "$image"
	echo "apfs_core: all checks passed"
else
	# The core checks still run, so a failure there fails the test; the image
	# read did not, so the test is a skip (exit 77), never a pass.
	"$dir/check"
	echo "apfs_core: PARTIAL SKIP image: hdiutil could not create an APFS image here"
	exit 77
fi
