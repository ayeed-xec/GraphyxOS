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
dir=$(cd "$dir" && pwd)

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
# The unit tests write deliberately illegal mappings (ov_size 100 or 512, oid
# 4000 above nx_next_oid), so fsck judges fresh copies that only commit clean
# empty transactions: the same images age their queues and reopen.
mkdir -p "$dir/clean"
clean_plain="$dir/clean/plain.raw"
clean_roles="$dir/clean/roles.raw"
gzip -dc "$root/Tests/fixtures/apfs/plain.raw.gz" >"$clean_plain"
gzip -dc "$root/Tests/fixtures/apfs/roles.raw.gz" >"$clean_roles"
"$dir/txn_checkpoint" --clean "$clean_plain" "$clean_roles"
# A full checkpoint commit on a container big enough to need CABs: mkapfs a
# sparse 8 TiB image (65536 chunks, 521 CIBs, 2 CABs), commit, reopen, fsck
# on macOS.  The image only stays sparse on a filesystem that keeps holes
# (APFS, ext4, xfs); where it would be dense, run it only if the disk can
# hold it.
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" -I"$library/src" \
	-o "$dir/mkapfs" "$root/Boot/mkapfs"/*.c \
	"$library/src/fletcher.c" "$library/src/hash.c" "$library/src/unicode_tables.c"
cab_src="$dir/cab-src"
mkdir -p "$cab_src/sub"
printf 'hello cab\n' >"$cab_src/hello.txt"
cab="$dir/cab-8t.raw"
sparse_probe="$dir/sparse-probe"
if command -v truncate >/dev/null 2>&1; then
	truncate -s 10G "$sparse_probe"
else
	mkfile -n 10g "$sparse_probe"
fi
# Allocated KiB: 10485760 means the zeros were written; a hole is near zero.
sparse_kb=$(du -k "$sparse_probe" | {
	read kb _
	echo "$kb"
})
rm "$sparse_probe"
cab_done=0
if [ "$sparse_kb" -lt 10485760 ]; then
	"$dir/mkapfs" -s 8388608 "$cab_src" "$cab"
	"$dir/txn_checkpoint" --write "$cab"
	cab_done=1
else
	echo "apfs_core: SKIP cab checkpoint: filesystem keeps no holes"
fi
# Apple's own tools judge the images the writer changed, on macOS only.
if [ "$(uname -s)" = Darwin ] && [ -x /sbin/fsck_apfs ]; then
	imgs="$clean_plain $clean_roles"
	if [ "$cab_done" -eq 1 ]; then imgs="$imgs $cab"; fi
	bad=0
	for img in $imgs; do
		tag=$(basename "$img" .raw)
		attach=$(hdiutil attach -nomount -readonly -nobrowse \
			-imagekey diskimage-class=CRawDiskImage "$img")
		read -r dev _ <<<"$attach"
		if [ -z "$dev" ]; then
			echo "apfs_core: hdiutil could not attach $tag: $(printf '%s' "$attach" | tr '\n' ' ')" >&2
			bad=1
			continue
		fi
		set +e
		/sbin/fsck_apfs -n "$dev" >"$dir/$tag.fsck" 2>&1
		rc=$?
		set -e
		echo "apfs_core: fsck_apfs -n $tag exit $rc"
		while IFS= read -r line; do
			echo "apfs_core: fsck_apfs -n $tag: $line"
		done <"$dir/$tag.fsck"
		hdiutil detach "$dev" >/dev/null 2>&1 || true
		# A fixture last mounted by a newer macOS and the default overallocation
		# policy are not rejections; any other warning, error or invalid object is.
		grep -vE 'warning: (container has been mounted by APFS version|disabling overallocation repairs by default)' \
			"$dir/$tag.fsck" >"$dir/$tag.keep" || true
		if [ "$rc" -ne 0 ] || grep -qiE 'warning|error|invalid|orphan|could not' "$dir/$tag.keep"; then
			echo "apfs_core: fsck_apfs rejected $tag" >&2
			bad=1
			continue
		fi
		mnt=$(mktemp -d "$dir/$tag.mnt.XXXXXX")
		set +e
		mout=$(hdiutil attach -readonly -nobrowse -mountpoint "$mnt" \
			-imagekey diskimage-class=CRawDiskImage "$img" 2>&1)
		mrc=$?
		set -e
		if [ "$mrc" -ne 0 ]; then
			echo "apfs_core: mount $tag hdiutil attach exit $mrc: $(printf '%s' "$mout" | tr '\n' ' ')" >&2
			bad=1
			continue
		fi
		case "$tag" in
		cab*)
			want="hello cab"
			got=$(cat "$mnt/hello.txt" 2>/dev/null) || got=""
			;;
		*)
			want="9d200b2d74126958ddf9cd6b7d955a8bfb324b3228bdaebfb8d24baa10bd261e"
			got=$(shasum -a 256 "$mnt/readme.txt" 2>/dev/null) || got=""
			got=${got%% *}
			;;
		esac
		if [ "$got" != "$want" ]; then
			echo "apfs_core: diag mount $tag got [$got] want [$want] listing [$(ls -A "$mnt" 2>/dev/null | tr '\n' ' ')]"
		fi
		hdiutil detach "$mnt" >/dev/null 2>&1 || true
		if [ "$got" != "$want" ]; then
			echo "apfs_core: mount of $tag did not show the fixture files" >&2
			bad=1
			continue
		fi
		echo "apfs_core: mount $tag ok"
	done
	if [ "$bad" -ne 0 ]; then
		exit 1
	fi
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
