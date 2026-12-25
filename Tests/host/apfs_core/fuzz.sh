#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libFuzzer harness over apfs_nx_open, omap, btree and volume readers, seeded
# from an APFS image. FUZZ_SECONDS sets the run time (default 30).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_fuzz.XXXXXX")}
mkdir -p "$dir/corpus"
secs=${FUZZ_SECONDS:-30}
library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

image=${APFS_IMAGE:-}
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

if clang -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	-std=gnu11 -O1 -g -I"$library/include" \
	-o "$dir/fuzz" "${units[@]}" "$root/Tests/host/apfs_core/fuzz.c" 2>/dev/null; then
	"$dir/fuzz" -max_total_time="$secs" -print_final_stats=1 -artifact_prefix="$dir/" \
		"$dir/corpus"
else
	clang -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		-DAPFS_FUZZ_STANDALONE -I"$library/include" \
		-o "$dir/fuzz_standalone" "${units[@]}" "$root/Tests/host/apfs_core/fuzz.c"
	for seed in "$dir"/corpus/*; do
		if [ -f "$seed" ]; then
			"$dir/fuzz_standalone" "$seed"
		fi
	done
fi
