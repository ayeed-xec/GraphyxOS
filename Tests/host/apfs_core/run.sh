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
# Container transactions and checkpoints against copies of the macOS fixtures.
mkdir -p "$dir/fixtures"
for gz in "$root"/Tests/fixtures/apfs/*.raw.gz; do
	gzip -dc "$gz" >"$dir/fixtures/$(basename "$gz" .gz)"
done
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" \
	-o "$dir/txn_checkpoint" \
	"${units[@]}" "$root/Tests/host/apfs_core/txn_checkpoint.c"
# The pool queue of every checkpoint in every fixture, compared with the allocator.
"$dir/txn_checkpoint" --scan "$dir"/fixtures/*.raw
plain="$dir/fixtures/plain.raw"
roles="$dir/fixtures/roles.raw"
"$dir/txn_checkpoint" "$plain" "$roles"
# Apple's own tools judge the images the writer changed, on macOS only.
if [ "$(uname -s)" = Darwin ] && [ -x /sbin/fsck_apfs ]; then
	for img in "$plain" "$roles"; do
		tag=$(basename "$img" .raw)
		attach=$(hdiutil attach -nomount -readonly -nobrowse \
			-imagekey diskimage-class=CRawDiskImage "$img")
		read -r dev _ <<<"$attach"
		if [ -z "$dev" ]; then
			echo "apfs_core: hdiutil could not attach $tag" >&2
			exit 1
		fi
		set +e
		/sbin/fsck_apfs -n "$dev" >"$dir/$tag.fsck" 2>&1
		rc=$?
		set -e
		echo "apfs_core: fsck_apfs -n $tag exit $rc"
		cat "$dir/$tag.fsck"
		hdiutil detach "$dev" >/dev/null 2>&1 || true
		if [ "$rc" -ne 0 ] || grep -qiE 'warning|error|invalid' "$dir/$tag.fsck"; then
			echo "apfs_core: fsck_apfs rejected $tag" >&2
			exit 1
		fi
		mnt=$(mktemp -d "$dir/$tag.mnt.XXXXXX")
		hdiutil attach -readonly -nobrowse -mountpoint "$mnt" \
			-imagekey diskimage-class=CRawDiskImage "$img" >/dev/null
		got=$(shasum -a 256 "$mnt/readme.txt" 2>/dev/null) || got=""
		got=${got%% *}
		hdiutil detach "$mnt" >/dev/null 2>&1 || true
		if [ "$got" != "9d200b2d74126958ddf9cd6b7d955a8bfb324b3228bdaebfb8d24baa10bd261e" ]; then
			echo "apfs_core: mount of $tag did not show the fixture files" >&2
			exit 1
		fi
		echo "apfs_core: mount $tag ok"
	done
fi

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
