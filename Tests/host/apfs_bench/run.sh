#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/apfs_bench.XXXXXX")}
reps=${1:-5}
mkdir -p "$dir"

library="$root/Kernel/libapfs"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
clang -std=gnu11 -O2 -g -Wall -Wextra -Werror -Wshadow \
	-I"$library/include" \
	-o "$dir/bench" \
	"${units[@]}" "$root/Tests/host/apfs_bench/bench.c"

attach() {
	local d="" mnt="" first last line
	while IFS= read -r line; do
		read -r first _ <<<"$line"
		case $first in
		/dev/disk*) ;;
		*) continue ;;
		esac
		[ -n "$d" ] || d=$first
		last=${line##*[[:space:]]}
		case $last in
		/dev/*) ;;
		/*) [ -n "$mnt" ] || mnt=$last ;;
		esac
	done < <(hdiutil attach -readonly -noverify -nobrowse -mountrandom "$dir/mnt" "$1")
	printf '%s %s\n' "$d" "$mnt"
}

for gz in "$root"/Tests/fixtures/apfs/*.raw.gz; do
	name=$(basename "$gz" .raw.gz)
	raw="$dir/$name.raw"
	[ -f "$raw" ] || gzip -dc "$gz" >"$raw"
	"$dir/bench" lib "$name" "$raw" "$reps"
	if [ "${APFS_BENCH_MACOS:-0}" = 1 ]; then
		mkdir -p "$dir/mnt"
		cp "$raw" "$dir/$name.copy.raw"
		ln "$dir/$name.copy.raw" "$dir/$name.cdr"
		for r in $(seq "$reps"); do
			read -r disk mnt < <(attach "$dir/$name.cdr")
			status=0
			"$dir/bench" os "$name" "$mnt" 1 cold || status=$?
			if [ "$r" = "$reps" ]; then "$dir/bench" os "$name" "$mnt" "$reps" warm || status=$?; fi
			hdiutil detach "$disk" >/dev/null
			[ "$status" = 0 ]
		done
	fi
done
