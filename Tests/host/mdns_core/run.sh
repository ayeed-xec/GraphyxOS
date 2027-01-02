#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# mDNSResponder's core and its server for programs on the host, with the patch series:
# see test.toml. The long fuzzing run is fuzz.sh. A lane whose tool is missing prints
# PARTIAL SKIP.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "mdns_core: SKIP: the sockets of the programs are for Linux only"
	exit 0
fi
mkdir -p "$root/.scratch/mdns_core"
dir=${BUILD_DIR:-$(mktemp -d "$root/.scratch/mdns_core/run.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/mdns_core/library.sh
. "$root/Tests/host/mdns_core/library.sh" >"$dir/patches.log"

# lane <name> <compiler and flags>: both programs, and the seeds of both fuzzers.
lane() {
	local out="$dir/$1" part
	shift
	objects "$out" "$@" -DFUZZ_ALONE
	for part in core client; do
		program "$out" "${part}_check" "$@"
		mkdir "$out/$part-seeds"
		"$out/${part}_check" seeds "$out/$part-seeds"
		"$out/${part}_check" >"$out/$part.result"
	done
	program "$out" fuzz_packet "$@"
	program "$out" fuzz_client "$@"
	"$out/fuzz_packet" "$out"/core-seeds/*
	"$out/fuzz_client" "$out"/client-seeds/*
	cat "$out/core.result" "$out/client.result" >"$out/result"
}

# The lanes share nothing but the sources, so they run side by side.
names=(clang memory optimized)
lane clang clang -O1 "${clang_sanitizers[@]}" >"$dir/clang.log" 2>&1 &
lanes=($!)
lane memory clang -O1 "${memory[@]}" >"$dir/memory.log" 2>&1 &
lanes+=($!)
lane optimized clang -O2 >"$dir/optimized.log" 2>&1 &
lanes+=($!)
if command -v gcc-14 >/dev/null 2>&1; then
	names+=(portable)
	# gcc takes no list of functions, so it leaves out the whole check.
	lane portable gcc-14 -O1 "${sanitizers[@]}" -fno-sanitize=bounds >"$dir/portable.log" 2>&1 &
	lanes+=($!)
else
	echo "mdns_core: PARTIAL SKIP portable: gcc-14 is not installed"
fi
status=0
for i in "${!lanes[@]}"; do
	wait "${lanes[$i]}" || {
		echo "mdns_core: lane ${names[$i]} failed" >&2
		status=1
	}
	cat "$dir/${names[$i]}.log"
done
[ "$status" -eq 0 ] || exit 1
for name in "${names[@]}"; do
	cmp "$dir/clang/result" "$dir/$name/result"
done
total=0
while read -r _ count _; do
	total=$((total + count))
done <"$dir/clang/result"
echo "mdns_core: $total checks, 0 failed in every lane"
