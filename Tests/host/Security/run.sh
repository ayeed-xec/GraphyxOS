#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The certificates of Security.framework on the host: see test.toml. The long fuzzing
# run is fuzz.sh.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "Security: SKIP: the shims stand in for macOS on Linux only"
	exit 77
fi
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/Security.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/Security/library.sh
. "$root/Tests/host/Security/library.sh"

mkdir "$dir/seeds"
clang -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	-o "$dir/mkseeds" "$here/seeds.c"
"$dir/mkseeds" "$dir/seeds"

# lane <name> <sanitizers>
lane() {
	build "$dir/$1" "$2" -DFUZZ_ALONE "$here/fuzz.c"
	"$dir/$1" "$dir"/seeds/*
}
lane address -fsanitize=address,undefined
# Only MSan sees a value that was never set. The stage-1 LLVM has no runtime for it, so
# there the lane is left out, by name; the corecrypto CI matrix, which runs this suite too,
# has a clang with it and sets LIBCC_REQUIRE_TOOLCHAIN=1, where a missing runtime fails.
if printf 'int main(void) { return 0; }\n' |
	clang -fsanitize=memory -x c - -o "$dir/probe" 2>/dev/null; then
	lane memory -fsanitize=memory
elif [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
	echo "Security: clang with a MemorySanitizer runtime is required here" >&2
	exit 1
else
	echo "Security: PARTIAL SKIP memory: clang has no MemorySanitizer runtime"
fi
