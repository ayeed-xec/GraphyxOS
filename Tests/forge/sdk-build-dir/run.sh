#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# `forge sdk` with the questions of xcrun answers for the SDK that is staged in BUILD_DIR, as
# `forge sdk` without them stages it there. Kernel/make.sh asks it that way, and got no SDK when
# the build directory was not build/.
#
#   FORGE=<forge> Tests/forge/sdk-build-dir/run.sh
#
# Every run works in a new directory under forge-tests/ in BUILD_DIR (default: build/).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
: "${FORGE:?names the forge to test}"
tests=${BUILD_DIR:-$root/build}/forge-tests
mkdir -p "$tests"
work=$(cd "$(mktemp -d "$tests/sdk-build-dir.XXXXXX")" && pwd)
cd "$root"

ask() {
	BUILD_DIR=$1 "$FORGE" sdk -t x86_64-graphyx -sdk macosx -show-sdk-path 2>&1
}

mkdir -p "$work/staged/x86_64-graphyx/sysroot" "$work/empty"
answer=$(ask "$work/staged") || {
	echo "sdk-build-dir: no answer for a staged SDK: $answer" >&2
	exit 1
}
[[ "$answer" == "$work/staged/x86_64-graphyx/sysroot" ]] || {
	echo "sdk-build-dir: the SDK is said to be at $answer" >&2
	exit 1
}
if answer=$(ask "$work/empty"); then
	echo "sdk-build-dir: an SDK that is not staged is said to be at $answer" >&2
	exit 1
fi
echo "sdk-build-dir: 2 checks passed"
