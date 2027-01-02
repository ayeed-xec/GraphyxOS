#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Testing branch only. The fuzzer of run.sh from ir.tar.xz: powerd's sources as run.sh compiles
# them with clang 18, in LLVM's language for Linux, so that a machine without our toolchain can
# build it. It only builds, into FUZZ_OUT, for Tools/ci/fuzz-run.sh. ir.commit names the commit
# that the archive was made from.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
root="$(cd "$here/../../.." && pwd -P)"
cc=${BLOCKS_CC:-clang}
link=${LINK_CC:-$cc} # where clang 18 has no runtime of its own
copy=$(command -v llvm-objcopy || command -v llvm-objcopy-18)
out=$FUZZ_OUT/powerd.build
mkdir -p "$out"
tar -xJf "$here/ir.tar.xz" -C "$out"
# shellcheck disable=SC2054 # the commas belong to the flag
sanitize=(-fsanitize=address,undefined -fno-sanitize=alignment,function -fno-sanitize-recover=all)
pids=()
for code in "$out"/*.ll; do
    ("$cc" -w -O1 "${sanitize[@]}" -fsanitize=fuzzer-no-link -c -o "$code.o" "$code"
    "$copy" --redefine-syms="$here/symbols.txt" "$code.o") &
    pids+=("$!")
done
for pid in "${pids[@]}"; do
    wait "$pid"
done
flags=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -D_GNU_SOURCE "${sanitize[@]}"
    -isystem "$root/Tests/host/cf_xpc_bridge/include")
"$link" "${flags[@]}" -fsanitize=fuzzer-no-link -c -o "$out/system.o" "$here/system.c"
"$link" "${flags[@]}" -fsanitize=fuzzer-no-link -o "$out/check" "$here/check.c" "$out/system.o" "$out"/*.ll.o -lm
"$out/check" >"$out/check.log" 2>&1
"$link" "${flags[@]}" -fsanitize=fuzzer -o "$FUZZ_OUT/handlers" "$here/fuzz.c" "$out/system.o" "$out"/*.ll.o -lm
echo "-max_len=900 -timeout=20 -dict=$here/fuzz.dict" >"$FUZZ_OUT/handlers.flags"
