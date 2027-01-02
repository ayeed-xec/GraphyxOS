#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The platform layer of mDNSResponder on the host: see test.toml. A lane whose tool is
# missing prints PARTIAL SKIP.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "mdns_platform: SKIP: system_linux.c is for Linux only"
	exit 0
fi
mkdir -p "$root/.scratch/mdns_platform"
dir=${BUILD_DIR:-$(mktemp -d "$root/.scratch/mdns_platform/run.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/mdns_platform/library.sh
. "$root/Tests/host/mdns_platform/library.sh" >"$dir/patches.log"

# lane <name> <compiler and flags>: all four programs.
lane() {
	local out="$dir/$1" part
	shift
	objects "$out" "$@"
	for part in loop settings hosts network; do
		platform_program "$out" "${part}_check" "$@"
		mkdir "$out/$part.files"
		"$out/${part}_check" "$out/$part.files" >"$out/$part.result"
		cat "$out/$part.result"
	done
}

names=(clang optimized)
lane clang clang -O1 "${clang_sanitizers[@]}" >"$dir/clang.log" 2>&1 &
lanes=($!)
lane optimized clang -O2 >"$dir/optimized.log" 2>&1 &
lanes+=($!)
if command -v gcc-14 >/dev/null 2>&1; then
	names+=(portable)
	# gcc takes no list of functions, so it leaves out the whole check.
	lane portable gcc-14 -O1 "${sanitizers[@]}" -fno-sanitize=bounds >"$dir/portable.log" 2>&1 &
	lanes+=($!)
else
	echo "mdns_platform: PARTIAL SKIP portable: gcc-14 is not installed"
fi
status=0
for i in "${!lanes[@]}"; do
	wait "${lanes[$i]}" || {
		echo "mdns_platform: lane ${names[$i]} failed" >&2
		status=1
	}
	cat "$dir/${names[$i]}.log"
done
[ "$status" -eq 0 ] || exit 1
echo "mdns_platform: 0 failed in every lane"
