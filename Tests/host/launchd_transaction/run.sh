#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Services/launchd/src/transaction.c: the keys, the state of a job and how it is ended, with
# the kernel's side played by Tests/host/libxpc_transaction/kernel.c. Built twice into a new
# directory, with AddressSanitizer and UndefinedBehaviorSanitizer and optimised.
#
# LAUNCHD_SRC names another copy of Services/launchd/src.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_transaction"
	dir=$(mktemp -d "$root/.scratch/launchd_transaction/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}
src=${LAUNCHD_SRC:-$root/Services/launchd/src}
kernel=$root/Tests/host/libxpc_transaction

flags=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -I"$src" -I"$kernel")
files=("$src/transaction.c" "$src/plist.c" "$src/hash.c" "$src/log.c"
	"$kernel/kernel.c" "$here/check.c")

"$cc" "${flags[@]}" -O1 -g \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer -o "$dir/check-asan" "${files[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/check-asan"

"$cc" "${flags[@]}" -O2 -o "$dir/check-opt" "${files[@]}"
"$dir/check-opt"
echo "launchd_transaction: both builds passed"
