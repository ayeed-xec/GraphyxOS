#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The readers of keys, signatures and padded blocks in Kernel/libcc_kext on
# changed input, with ASan and UBSan: see fuzz.c. FUZZ_ROUNDS and TEST_SEED
# choose how much of it and which; LIBFUZZER_SECONDS adds a run of libFuzzer,
# where clang has it, that starts from the same inputs.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
here="$root/Tests/host/libcc_kext_keys_fuzz"
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_keys_fuzz.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
flags=(-std=gnu11 -O1 -g -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -I"$library/include"
	-fno-sanitize-recover=all)

# fuzz <compiler> <seed>
fuzz()
{
	"$1" "${flags[@]}" -fsanitize=address,undefined -o "$dir/$1" "${units[@]}" "$here/fuzz.c"
	"$dir/$1" "${FUZZ_ROUNDS:-100000}" "$2" "$here/seeds.txt"
}

seed=${TEST_SEED:-1}
gcc=""
if command -v gcc-14 >/dev/null 2>&1; then
	fuzz gcc-14 "$((seed + 1))" &
	gcc=$!
else
	echo "libcc_kext_keys_fuzz: PARTIAL SKIP gcc-14: not installed"
fi
fuzz clang "$seed"
[ -z "$gcc" ] || wait "$gcc"

if [ -n "${LIBFUZZER_SECONDS:-}" ]; then
	clang "${flags[@]}" -DFUZZ_NO_MAIN -fsanitize=fuzzer,address,undefined \
		-o "$dir/libfuzzer" "${units[@]}" "$here/fuzz.c"
	mkdir "$dir/corpus"
	"$dir/clang" -w "$dir/corpus" "$here/seeds.txt"
	"$dir/libfuzzer" -max_total_time="$LIBFUZZER_SECONDS" -max_len=1200 \
		-artifact_prefix="$dir/" "$dir/corpus"
fi
echo "libcc_kext_keys_fuzz: every reading was the one encoding"
