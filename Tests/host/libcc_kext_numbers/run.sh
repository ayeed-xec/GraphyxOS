#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The number engine of Kernel/libcc_kext (src/ccn) against Python's integers:
# see test.toml. A lane whose tool is missing prints PARTIAL SKIP, and
# LIBCC_REQUIRE_TOOLCHAIN=1 makes that a failure for the sanitizers.
#
# cases.txt is what `cases.py 1 45` writes. NUMBERS_CASES names another file, for
# a longer run: cases.py <seed> <rounds> makes one.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_numbers.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
suite="$root/Tests/host/libcc_kext_numbers"
. "$root/Tests/host/libcc_kext_units.sh"

cases=${NUMBERS_CASES:-"$suite/cases.txt"}

# build <program> <arch> <compiler> [flags]
build()
{
	local out="$dir/$1" arch=$2 cc=$3 units=()
	shift 3
	while IFS= read -r line; do units+=("$line"); done < <(
		find "$library/src/ccn" "$library/src/digest" "$library/src/rand" -name '*.c' | sort
		cc_accel_units "$library" "$arch"
	)
	"$cc" -std=gnu11 -Wall -Wextra -Werror "$@" -I"$library/include" -o "$out" \
		"${units[@]}" "$library"/src/modes/aes_{core,dispatch,ni}.c \
		"$library/src/mac/hmac.c" "$library/src/misc/cc_misc.c" \
		"$library/src/cpu/probe.c" "$suite/check.c" "$suite/integers.c"
}

skip()
{
	echo "libcc_kext_numbers: PARTIAL SKIP $1" >&2
	[ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" != 1 ] || exit 1
}

# first <flag> <compiler>...: the first compiler that links with the flag.
first()
{
	local flag=$1 compiler
	shift
	for compiler in "$@"; do
		if command -v "$compiler" >/dev/null 2>&1 &&
			printf 'int main(void) { return 0; }\n' |
			"$compiler" -x c "$flag" -o "$dir/probe" - >/dev/null 2>&1; then
			echo "$compiler"
			return
		fi
	done
}

lanes=()
pids=()
# lane <what> <program> <build arguments> -- [runner]
lane()
{
	local what=$1 program=$2 log="$dir/lane${#lanes[@]}" how=()
	shift 2
	while [ "$1" != -- ]; do
		how+=("$1")
		shift
	done
	shift
	lanes+=("$what")
	(
		set -e
		build "$program" "${how[@]}"
		"$@" "$dir/$program" <"$cases"
	) >"$log" 2>&1 &
	pids+=("$!")
}

arch=$(uname -m)
lane "accelerated" plain "$arch" clang -O2 -- env
lane "CC_NO_ACCEL=1" portable "$arch" clang -O2 -- env CC_NO_ACCEL=1

asan=$(first -fsanitize=address,undefined clang clang-18)
msan=$(first -fsanitize=memory clang clang-18)
if [ -n "$asan" ]; then
	lane "ASan and UBSan" asan "$arch" "$asan" -O1 -g -fsanitize=address,undefined \
		-fno-sanitize-recover=all -- env
else
	skip "ASan and UBSan: no compiler with their runtime"
fi
# The assembly carries no MSan shadow, so the portable paths only.
if [ -n "$msan" ]; then
	lane "MSan, CC_NO_ACCEL=1" msan "$arch" "$msan" -O1 -g -fsanitize=memory -- env CC_NO_ACCEL=1
else
	skip "MSan: no clang with its runtime"
fi
if [ "$arch" = x86_64 ]; then
	cross=$(first -static "${CC_AARCH64:-aarch64-linux-gnu-gcc}")
	qemu=${QEMU_AARCH64:-qemu-aarch64}
	# Not plain max: QEMU 8.2.10 with 2048-bit SVE gives wrong AES from the portable
	# code, at some addresses only. Nothing here uses SVE.
	qemu_cpu=max,sve=off,sme=off
	if [ -n "$cross" ] && command -v "$qemu" >/dev/null 2>&1; then
		lane "arm64 under qemu" arm64 aarch64 "$cross" -O2 -static -- "$qemu" -cpu "$qemu_cpu"
	else
		skip "arm64: no cross compiler or qemu"
	fi
fi

# Every lane has to end well, and to have made the same number of checks.
total=""
failed=0
for i in "${!lanes[@]}"; do
	status=0
	wait "${pids[$i]}" || status=$?
	last=$(tail -n 1 "$dir/lane$i")
	passed=""
	if [[ $last =~ ^numbers:\ ([0-9]+)\ passed,\ 0\ failed$ ]]; then
		passed=${BASH_REMATCH[1]}
	fi
	total=${total:-$passed}
	echo "${lanes[$i]}: ${passed:-failed}"
	if [ "$status" != 0 ] || [ -z "$passed" ] || [ "$passed" != "$total" ]; then
		tail -n 20 "$dir/lane$i" >&2
		failed=1
	fi
done
[ "$failed" = 0 ] || exit 1
echo "libcc_kext_numbers: $total passed, 0 failed in every lane"
