# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash
#
# Builds and runs one check of libaudiocore, for the run.sh of each suite, which
# sources this file: for arm64 under qemu, and then on the host under the address and
# undefined behaviour sanitizers. Both have to pass, and to do the same checks.
#
#   audiocore_suite <name>

audiocore_suite() {
	local name=$1 root dir library cross qemu
	root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
	dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/$name.XXXXXX")}
	mkdir -p "$dir"
	library=$root/Libraries/libaudiocore
	local sources=("$root/Tests/host/$name/check.c" "$library"/src/*.c)
	local flags=(-std=gnu11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes
		-Wmissing-prototypes -ffp-contract=off -I"$library/include" -I"$library/src")

	clang "${flags[@]}" -O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all \
		-o "$dir/check" "${sources[@]}" -lm
	"$dir/check" >"$dir/host.txt" || {
		cat "$dir/host.txt"
		return 1
	}

	cross=${CC_AARCH64:-aarch64-linux-gnu-gcc}
	qemu=${QEMU_AARCH64:-qemu-aarch64}
	if command -v "$cross" >/dev/null 2>&1 && command -v "$qemu" >/dev/null 2>&1; then
		"$cross" "${flags[@]}" -O2 -static -o "$dir/check-arm64" "${sources[@]}" -lm
		"$qemu" "$dir/check-arm64" >"$dir/arm64.txt" || {
			cat "$dir/arm64.txt"
			return 1
		}
		if [ "$(tail -n 1 "$dir/arm64.txt")" != "$(tail -n 1 "$dir/host.txt")" ]; then
			echo "$name: arm64 did other checks: $(tail -n 1 "$dir/arm64.txt")"
			return 1
		fi
	elif [ "$(uname -m)" != arm64 ]; then
		echo "$name: need $cross and $qemu, or an arm64 host" >&2
		return 1
	fi
	cat "$dir/host.txt"
}
