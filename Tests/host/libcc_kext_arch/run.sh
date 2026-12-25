#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The kernel library compiles for every architecture the kernel is built for.
# Each translation unit is compiled with -c for x86_64, arm64 and riscv64, so
# an unguarded intrinsic or a header that only exists on one architecture
# fails here instead of in the cross build of the whole tree. Linking is not
# the subject; every unit has to produce an object for all three. On a hosted
# aarch64 the shared CPU probe is also linked and run, because a feature word
# of 0 silently turns every accelerator back into the scalar oracle.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_arch.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

failed=0

# Hosted aarch64: the probe has to report the extensions this machine has.
# CC_NO_ACCEL=1 asks for the scalar oracles, so a zero word is correct there.
if [ "$(uname -m)" = arm64 ] && [ "${CC_NO_ACCEL:-0}" != 1 ]; then
	word="$dir/feature_word"
	if ! clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-I"$library/src/cpu" -I"$library/include" \
		-o "$word" "$library/src/cpu/probe.c" \
		"$root/Tests/host/libcc_kext_arch/feature_word.c"; then
		echo "libcc_kext_arch: hosted arm64: the feature word driver did not build" >&2
		failed=$((failed + 1))
	elif ! "$word"; then
		echo "libcc_kext_arch: hosted arm64: cc_cpu_features()->have is 0" >&2
		failed=$((failed + 1))
	fi
fi

archs=(x86_64 arm64 riscv64)
# Indexed in step with archs: macOS's bash 3.2 has no associative arrays. The
# architecture this machine runs is compiled with the host clang; the other two
# need a cross compiler.
host=$(uname -m)
# The riscv compiler is named -14 in the CI image, so CC_RISCV64 wins when set.
riscv=${CC_RISCV64:-riscv64-linux-gnu-gcc}
case $host in
x86_64 | amd64) compilers=(clang "${CC_AARCH64:-aarch64-linux-gnu-gcc}" "$riscv") ;;
*) compilers=(x86_64-linux-gnu-gcc clang "$riscv") ;;
esac

# An architecture whose compiler is not installed is skipped with its reason,
# so a developer's machine reports what it could not check instead of failing
# over a toolchain it never had. CI sets LIBCC_REQUIRE_TOOLCHAIN=1, which turns
# every skip back into a failure.
skip=()
skipped=0
for i in "${!archs[@]}"; do
	skip[$i]=0
	if ! command -v "${compilers[$i]}" >/dev/null 2>&1; then
		if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
			echo "libcc_kext_arch: ${archs[$i]}: ${compilers[$i]} not found" >&2
			exit 1
		fi
		echo "libcc_kext_arch: PARTIAL SKIP ${archs[$i]}: ${compilers[$i]} is not installed" >&2
		skip[$i]=1
		skipped=$((skipped + 1))
	fi
done
if [ "$skipped" -eq "${#archs[@]}" ]; then
	echo "libcc_kext_arch: SKIP: no compiler for any of ${archs[*]}"
	exit 0
fi

for i in "${!archs[@]}"; do
	arch=${archs[$i]}
	[ "${skip[$i]}" -eq 1 ] && continue
	cc=${compilers[$i]}
	mkdir -p "$dir/$arch"
	for unit in "${units[@]}"; do
		rel=${unit#"$library"/}
		obj="$dir/$arch/${rel//\//_}.o"
		err="$dir/$arch/${rel//\//_}.err"
		if ! "$cc" -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
			-I"$library/include" -c "$unit" -o "$obj" 2>"$err"; then
			first=$(grep -m1 -E 'error:|fatal error:' "$err" || head -n 1 "$err")
			echo "libcc_kext_arch: $arch: $rel: $first" >&2
			failed=$((failed + 1))
		fi
	done
done

total=$(((${#archs[@]} - skipped) * ${#units[@]}))
if [ "$failed" -ne 0 ]; then
	echo "libcc_kext_arch: failed to compile $failed of $total units" >&2
	exit 1
fi
echo "libcc_kext_arch: $((${#archs[@]} - skipped)) archs x ${#units[@]} units compiled, 0 failed, $skipped skipped"
