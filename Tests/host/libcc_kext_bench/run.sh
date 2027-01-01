#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The performance baseline for Kernel/libcc_kext (quality-bar item 7). It
# checks one known vector per primitive, then times the public entry points
# over 64 KiB next to OpenSSL's in the same process and reports MiB/s,
# cycles/byte and the ratio to OpenSSL. RSA, EC and DH are timed by the
# operation.
#
# The binary stays at $BUILD_DIR/bench. To judge a speed, start it several times
# with LIBCC_KEXT_BENCH_JSON naming a new file each time: one process is not a
# measurement (see bench.c), and Tools/ci/bench-compare.sh and bench-floor.sh
# read a directory of such files.
#
# For the comparison of two commits:
#   BENCH_TREE         the tree whose library and bench are built (default: this
#                      one), so that both sides get the same flags.
#   BENCH_LINK_ORDERS  N: link the same objects in N more orders, as
#                      $BUILD_DIR/orders/1 to N. The order is a function of the
#                      number alone.
set -euo pipefail

root=${BENCH_TREE:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)}
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_bench.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$root/Kernel/libcc_kext/src" -name '*.c' | sort)

cc=(clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion
	-I"$library/include" -I"$library/src/cpu" -O2)
# On x86_64 every function starts on a cache line. Where the linker puts a
# function is not what a commit decides, and the bench must not answer to it:
# with the compiler's 16 bytes the same objects, linked in another order, ran up
# to 7% apart in single rows, which Tools/ci/bench-compare.sh takes for a
# slowdown (Docs/design/LIBCC_KEXT-PROGRESS.md, "Placement").
case $(uname -m) in
x86_64 | amd64) cc+=(-falign-functions=64) ;;
esac
mkdir -p "$dir/objects"
# shellcheck disable=SC2016 # the inner shell expands these
printf '%s\0' "${units[@]}" |
	xargs -0 -P "$(getconf _NPROCESSORS_ONLN)" -I{} sh -c '
		unit=$1 out=$2
		shift 2
		exec "$@" -c -o "$out/$(echo "${unit##*/src/}" | tr / _).o" "$unit"' \
		sh {} "$dir/objects" "${cc[@]}"

objects=("$dir"/objects/*.o)
program=$dir/bench
build() {
	"${cc[@]}" -o "$program" \
		"${objects[@]}" "$root"/Tests/host/libcc_kext_bench/{bench,publickey}.c "$@"
}

ref_flags=(-DBENCH_OPENSSL=1)
if [ -n "${OPENSSL_PREFIX:-}" ]; then
	ref_flags+=(-I"$OPENSSL_PREFIX/include" -L"$OPENSSL_PREFIX/lib")
fi
ref_flags+=(-lcrypto)

have_ref=1
if ! build "${ref_flags[@]}" 2>"$dir/ref.log"; then
	have_ref=0
	if [ -n "${BENCH_JSON:-}" ]; then
		echo "error: OpenSSL libcrypto is needed for the ratio the gate compares; set" >&2
		echo "OPENSSL_PREFIX to an OpenSSL 3 installation (or install libssl-dev)." >&2
		cat "$dir/ref.log" >&2
		exit 1
	fi
	echo "libcc_kext_bench: no OpenSSL libcrypto (set OPENSSL_PREFIX); the ratio column stays" >&2
	echo "empty and Tools/ci/bench-compare.sh would refuse this run." >&2
	build
fi

orders=${BENCH_LINK_ORDERS:-0}
if [ "$orders" -gt 0 ]; then
	flags=()
	[ "$have_ref" -eq 0 ] || flags=("${ref_flags[@]}")
	sorted=("${objects[@]}")
	mkdir "$dir/orders"
	for order in $(seq 1 "$orders"); do
		objects=()
		while IFS= read -r line; do objects+=("$line"); done < <(
			printf '%s\n' "${sorted[@]}" | shuf --random-source=<(yes "order $order")
		)
		program=$dir/orders/$order
		build ${flags[@]+"${flags[@]}"}
		# The same bytes again would be one placement measured twice.
		if cmp -s "$program" "$dir/bench"; then
			echo "error: link order $order gave the program of the sorted order" >&2
			exit 1
		fi
	done
	echo "libcc_kext_bench: linked in $orders more orders"
fi

if [ -n "${BENCH_JSON:-}" ]; then
	export LIBCC_KEXT_BENCH_JSON=$BENCH_JSON
fi
if [ "$have_ref" -eq 0 ]; then
	echo "libcc_kext_bench: built without the reference"
fi
"$dir/bench"
