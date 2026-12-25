#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The digest interface's ABI, as both sides of the boundary see it. A kernel
# translation unit includes the contract
# (`Kernel/xnu/EXTERNAL_HEADERS/corecrypto/ccdigest.h`) and sizes its context
# with that header's macros; this library includes
# `Kernel/libcc_kext/include/corecrypto/ccdigest.h` and works the same bytes.
# If the two disagree, the kernel hands a 108-byte context to a function that
# writes a larger one.
#
# The same program is compiled twice, once with each header first on the
# include path -- the order a kernel unit and a library unit actually get --
# and the two reports must be identical.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_contract.XXXXXX")}
mkdir -p "$dir"

contract="$root/Kernel/xnu/EXTERNAL_HEADERS"
own="$root/Kernel/libcc_kext/include"

clang -std=gnu11 -Wall -Wextra -Werror -o "$dir/contract" \
	"$root/Tests/host/libcc_kext_contract/layout.c" -I"$contract" -I"$own"
clang -std=gnu11 -Wall -Wextra -Werror -o "$dir/own" \
	"$root/Tests/host/libcc_kext_contract/layout.c" -I"$own" -I"$contract"

"$dir/contract" >"$dir/contract.txt"
"$dir/own" >"$dir/own.txt"

passed=0
failed=0
check()
{
	if [ "$2" = "$3" ]; then
		passed=$((passed + 1))
	else
		printf '  %s\n    kernel sees %s\n    library sees %s\n' "$1" "$2" "$3" >&2
		failed=$((failed + 1))
	fi
}

while IFS=$'\t' read -r what kernel _ library; do
	check "$what" "$kernel" "$library"
done < <(paste "$dir/contract.txt" "$dir/own.txt")

printf 'libcc_kext_contract: %d passed, %d failed\n' "$passed" "$failed"
[ "$failed" -eq 0 ]
