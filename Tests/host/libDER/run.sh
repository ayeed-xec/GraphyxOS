#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# libDER with its patch series on the host: see test.toml. The long fuzzing run is
# fuzz.sh. A lane whose tool is missing prints PARTIAL SKIP.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libDER.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/libDER/library.sh
. "$root/Tests/host/libDER/library.sh"

# lane <name> <compiler and flags>: both programs. gcc has no blocks, and so fewer checks.
lane() {
	local out="$dir/$1"
	shift
	mkdir "$out" "$out/seeds"
	"$@" "${common[@]}" -o "$out/check" "$suite/check.c" "${library[@]}"
	"$@" "${common[@]}" -DFUZZ_ALONE -o "$out/fuzz" "$suite/fuzz.c" "${library[@]}"
	"$out/check" seeds "$out/seeds"
	"$out/fuzz" "$out"/seeds/*
	"$out/check" >"$out/result"
}

# The lanes share nothing but the sources, so they run side by side.
san=(-O1 -fsanitize=address -fsanitize=undefined -fno-sanitize-recover=all)
names=(clang optimized)
lane clang clang "${san[@]}" -fblocks >"$dir/clang.log" 2>&1 &
lanes=($!)
lane optimized clang -O2 -fblocks >"$dir/optimized.log" 2>&1 &
lanes+=($!)
if command -v gcc-14 >/dev/null 2>&1; then
	names+=(portable)
	lane portable gcc-14 "${san[@]}" -Wno-attributes >"$dir/portable.log" 2>&1 &
	lanes+=($!)
else
	echo "libDER: PARTIAL SKIP portable: gcc-14 is not installed"
fi
status=0
for i in "${!lanes[@]}"; do
	wait "${lanes[$i]}" || {
		echo "libDER: lane ${names[$i]} failed" >&2
		status=1
	}
	cat "$dir/${names[$i]}.log"
	[ ! -f "$dir/${names[$i]}/result" ] || cat "$dir/${names[$i]}/result"
done
[ "$status" -eq 0 ] || exit 1
cmp "$dir/clang/result" "$dir/optimized/result"
read -r _ count _ failed _ <"$dir/clang/result"
echo "libDER: $count checks, $failed failed in every lane"
