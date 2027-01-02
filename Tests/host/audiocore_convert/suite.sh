# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash
#
# Builds and runs one check of libaudiocore, and of code that uses it, for the run.sh of
# each suite, which sources this file: on the host under the address and undefined
# behaviour sanitizers, and for arm64 under qemu at the same time. Both have to pass, and
# to do the same checks.
#
#   audiocore_suite <name> [<another library, a source or a flag>]...
#
# Libraries and sources are named from the root.

audiocore_suite() {
	local name=$1 root dir library cross qemu more
	shift
	root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
	dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/$name.XXXXXX")}
	mkdir -p "$dir"
	library=$root/Libraries/libaudiocore
	local sources=("$root/Tests/host/$name/check.c" "$library"/src/*.c)
	local flags=(-std=gnu11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes
		-Wmissing-prototypes -ffp-contract=off -I"$library/include" -I"$library/src")
	for more in "$@"; do
		case $more in
		-*)
			flags+=("$more")
			continue
			;;
		*.c)
			sources+=("$root/$more")
			continue
			;;
		esac
		sources+=("$root/$more"/src/*.c)
		flags+=(-I"$root/$more/include" -I"$root/$more/src")
		[ "$more" != Libraries/libmp3 ] || flags+=(-isystem "$root/Libraries/minimp3")
	done

	clang "${flags[@]}" -O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all \
		-o "$dir/check" "${sources[@]}" -lm
	"$dir/check" >"$dir/host.txt" &
	local host=$! arm64=

	cross=${CC_AARCH64:-aarch64-linux-gnu-gcc}
	qemu=${QEMU_AARCH64:-qemu-aarch64}
	if command -v "$cross" >/dev/null 2>&1 && command -v "$qemu" >/dev/null 2>&1; then
		"$cross" "${flags[@]}" -O2 -static -o "$dir/check-arm64" "${sources[@]}" -lm
		"$qemu" "$dir/check-arm64" >"$dir/arm64.txt" &
		arm64=$!
	elif [ "$(uname -m)" != arm64 ]; then
		echo "$name: need $cross and $qemu, or an arm64 host" >&2
		wait "$host" || cat "$dir/host.txt"
		return 1
	fi

	local failed=0
	if [ -n "$arm64" ]; then
		wait "$arm64" || failed=1
		wait "$host" || failed=1
		if [ "$(tail -n 1 "$dir/arm64.txt")" != "$(tail -n 1 "$dir/host.txt")" ]; then
			failed=1
			echo "$name: arm64 and the host did not do the same checks:"
		fi
		[ "$failed" -eq 0 ] || cat "$dir/arm64.txt"
	else
		wait "$host" || failed=1
	fi
	cat "$dir/host.txt"
	return "$failed"
}
