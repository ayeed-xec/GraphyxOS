#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libFuzzer harness over apfs_nx_open, omap, btree and volume readers, seeded
# from an APFS image, and beside it a second one that patches the image behind
# its checksums and lets the writer work on it (fuzz_patch.c).
# FUZZ_SECONDS sets the run time (default 30). With FUZZ_OUT set it only builds
# the two programs, with their seeds, flags and image, for Tools/ci/fuzz-run.sh
# (ADR-881), which runs them and keeps what they print out of a public log.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_fuzz.XXXXXX")}
mkdir -p "$dir/corpus"
secs=${FUZZ_SECONDS:-30}
library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

image=${APFS_IMAGE:-}
if [ -n "${FUZZ_OUT:-}" ] && [ -z "$image" ]; then
	for gz in "$root"/Tests/fixtures/apfs/*.raw.gz; do
		[ -f "$gz" ] || continue
		gzip -dc "$gz" >"$FUZZ_OUT/apfs.image"
		image=$FUZZ_OUT/apfs.image
		break
	done
fi
if [ -z "$image" ]; then
	src="$dir/src"
	mkdir -p "$src/sub"
	printf 'hello apfs core\n' >"$src/hello.txt"
	printf 'nested\n' >"$src/sub/nested.txt"
	if command -v hdiutil >/dev/null 2>&1 &&
		hdiutil create -quiet -volname apfsfuzz -srcfolder "$src" -fs APFS \
			-size 16m -format UDRW -o "$dir/seed.dmg" >/dev/null 2>&1 &&
		[ -f "$dir/seed.dmg" ]; then
		image="$dir/seed.dmg"
	fi
fi
if [ -n "$image" ]; then
	cp "$image" "$dir/corpus/full.img"
	dd if="$image" of="$dir/corpus/head16.bin" bs=4096 count=16 2>/dev/null
	dd if="$image" of="$dir/corpus/head64.bin" bs=4096 count=64 2>/dev/null
	dd if="$image" of="$dir/corpus/desc.bin" bs=4096 skip=1 count=32 2>/dev/null
fi

# compile <program> <flag>...: a harness with the whole library.
compile() {
	local program=$1 source=$2
	shift 2
	clang -std=gnu11 -O1 -g "$@" -fno-sanitize-recover=all -I"$library/include" \
		-o "$dir/$program" "${units[@]}" "$root/Tests/host/apfs_core/$source.c"
}

if [ -n "${FUZZ_OUT:-}" ]; then
	[ -n "$image" ] || {
		echo "apfs fuzz: no image to start from" >&2
		exit 1
	}
	compile fuzz fuzz -fsanitize=fuzzer,address,undefined
	compile fuzz_patch fuzz_patch -fsanitize=fuzzer,address,undefined
	cp "$dir/fuzz" "$FUZZ_OUT/apfs_core"
	cp -R "$dir/corpus" "$FUZZ_OUT/apfs_core.seeds"
	cp "$dir/fuzz_patch" "$FUZZ_OUT/apfs_patch"
	echo "-max_len=256 -len_control=0 -timeout=30" >"$FUZZ_OUT/apfs_patch.flags"
	echo "APFS_IMAGE=$image" >"$FUZZ_OUT/apfs_patch.env"
	exit 0
fi
if compile fuzz fuzz -fsanitize=fuzzer,address,undefined 2>/dev/null; then
	patcher=""
	if [ -n "$image" ]; then
		compile fuzz_patch fuzz_patch -fsanitize=fuzzer,address,undefined
		mkdir -p "$dir/patches"
		APFS_IMAGE="$image" "$dir/fuzz_patch" -max_total_time="$secs" -max_len=256 -len_control=0 -timeout=30 \
			-print_final_stats=1 -artifact_prefix="$dir/" "$dir/patches" >"$dir/patches.log" 2>&1 &
		patcher=$!
	fi
	rc=0
	"$dir/fuzz" -max_total_time="$secs" -print_final_stats=1 -artifact_prefix="$dir/" \
		"$dir/corpus" || rc=$?
	if [ -n "$patcher" ]; then
		wait "$patcher" || rc=$?
		tail -n 40 "$dir/patches.log"
	fi
	exit "$rc"
fi
compile fuzz_standalone fuzz -fsanitize=address,undefined -DAPFS_FUZZ_STANDALONE
for seed in "$dir"/corpus/*; do
	if [ -f "$seed" ]; then
		"$dir/fuzz_standalone" "$seed"
	fi
done
if [ -n "$image" ]; then
	compile fuzz_patch_standalone fuzz_patch -fsanitize=address,undefined -DAPFS_FUZZ_STANDALONE
	APFS_IMAGE="$image" "$dir/fuzz_patch_standalone"
fi
