#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The reachability decision (Manifests/SystemConfiguration/src/reachability_core.c) for every
# combination of its inputs, with clang and gcc under -Werror, ASan and UBSan: see check.c.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
here="$root/Tests/host/systemconfiguration_reachability"
source="$root/Manifests/SystemConfiguration/src"
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/systemconfiguration_reachability.XXXXXX")}
mkdir -p "$dir"

flags=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -Wshadow -I"$source"
	-fsanitize=address,undefined -fno-sanitize-recover=all)

last=""
for compiler in clang gcc-14; do
	if ! command -v "$compiler" >/dev/null 2>&1; then
		echo "systemconfiguration_reachability: PARTIAL SKIP $compiler: not installed"
		continue
	fi
	"$compiler" "${flags[@]}" -o "$dir/check-$compiler" "$source/reachability_core.c" "$here/check.c"
	last=$("$dir/check-$compiler")
done
[ -n "$last" ] || { echo "systemconfiguration_reachability: SKIP: no compiler"; exit 77; }
echo "$last"
