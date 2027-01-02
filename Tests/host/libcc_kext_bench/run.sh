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
# The library is compiled as it is shipped (ADR-762): with the code-generation
# flags of shipped-flags.txt, which is what `forge flags` prints for the two
# components built from these sources, and with nothing else that changes the
# code. Tests/toolchain/shipped-flags fails when the file and forge differ, or
# when a unit here gets another flag. BENCH_LANE chooses the component:
#
#   user    (default) libcorecrypto, the library of every program. The vector
#           code is on; this lane is compared with OpenSSL and held to floors.txt.
#   kernel  libcc_kext, the archive inside the kernel, whose flags keep the
#           compiler off the vector registers, with the vector code off as it is
#           in the kernel (ADR-680). clang only: gcc lacks one of the flags.
#
# shipped-flags.sh reads the file and compiles the units, for this suite and for
# Tests/host/libcc_kext_ct.
#
# What still differs from the shipped library: the compiler is the host's, the
# objects are the host's format, and the macros that choose the platform's side
# of a file (KERNEL, CC_USERSPACE) are not set, since that side needs its system.
#
# The binary stays at $BUILD_DIR/bench. To judge a speed, start it several times
# with LIBCC_KEXT_BENCH_JSON naming a new file each time: one process is not a
# measurement (see bench.c), and Tools/ci/bench-compare.sh and bench-floor.sh
# read a directory of such files.
#
#   run.sh                    build and run
#   run.sh --print-commands   one line a unit, its path and compile flags, and
#                             nothing built; BENCH_ARCH chooses the architecture
#                             (for Tests/toolchain/shipped-flags)
#
# For the comparison of two commits:
#   BENCH_TREE         the tree whose library and bench are built (default: this
#                      one), with the flags of its own record: what shipped
#                      then. A tree from before the record gets this tree's,
#                      and a line says so.
#   BENCH_LINK_ORDERS  N: link the same objects in N more orders, as
#                      $BUILD_DIR/orders/1 to N. The order is a function of the
#                      number alone.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=${BENCH_TREE:-$(cd "$here/../../.." && pwd)}
library="$root/Kernel/libcc_kext"
# shellcheck source=Tests/host/libcc_kext_bench/shipped-flags.sh
. "$here/shipped-flags.sh"

lane=${BENCH_LANE:-user}
status=0
shipped_load "$lane" || status=$?
if [ "$status" -ne 0 ]; then
	[ "$status" -ne 77 ] || echo "libcc_kext_bench: nothing to measure on this machine"
	exit "$status"
fi

# What every unit is compiled with besides its shipped flags: the language, the
# warnings and where the headers are.
common=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion
	-I"$library/include" -I"$library/src/cpu")

if [ "${1:-}" = --print-commands ]; then
	shipped_commands "${common[@]}"
	exit 0
fi

if ! shipped_lane_builds; then
	# The shipped flags or nothing: other flags in their place would time
	# another library (shipped-flags.sh).
	echo "libcc_kext_bench: SKIP: $(shipped_compiler) refuses the shipped flags of the $lane lane ($shipped_refusal)"
	exit 77
fi

dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_bench.XXXXXX")}
shipped_compile "$dir/objects" "${common[@]}"

# The harness is not the library: it is built as any program is. In the kernel
# lane it turns the vector code off before the first call.
harness=(clang "${common[@]}" -O2)
[ "$lane" = user ] || harness+=(-DBENCH_NO_ACCEL=1)
# On x86_64 the library's functions start on a cache line because the shipped
# flags say so (Docs/design/LIBCC_KEXT-PROGRESS.md, "Placement"); the harness's
# own functions get the same, so no row answers to where the linker put one.
case $(uname -m) in
x86_64 | amd64) harness+=(-falign-functions=64) ;;
esac
objects=("$dir"/objects/*.o)
program=$dir/bench
build() {
	"${harness[@]}" -o "$program" \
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
