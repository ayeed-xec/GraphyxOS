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
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
here=$root/Tests/host/libcc_kext_bench
library="$root/Kernel/libcc_kext"
record=${BENCH_SHIPPED_FLAGS:-$here/shipped-flags.txt}

lane=${BENCH_LANE:-user}
case $lane in
user) component=libcorecrypto ;;
kernel) component=libcc_kext ;;
*)
	echo "libcc_kext_bench: BENCH_LANE is user or kernel, not $lane" >&2
	exit 2
	;;
esac
case ${BENCH_ARCH:-$(uname -m)} in
x86_64 | amd64) target=x86_64-graphyx ;;
arm64 | aarch64) target=arm64-graphyx ;;
*)
	echo "libcc_kext_bench: SKIP: the library is not shipped for $(uname -m)"
	exit 77
	;;
esac

# The flags of a unit: the line of the record that names it, or the `*` line.
declare -A own_flags=()
shipped=
while read -r row_component row_target row_file row_flags; do
	[ "$row_component $row_target" = "$component $target" ] || continue
	if [ "$row_file" = "*" ]; then shipped=$row_flags; else own_flags[$row_file]=$row_flags; fi
done <"$record"
if [ -z "$shipped" ]; then
	echo "error: $record has no line for $component on $target" >&2
	exit 1
fi

units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# What every unit is compiled with besides its shipped flags: the language, the
# warnings and where the headers are.
common=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion
	-I"$library/include" -I"$library/src/cpu")

if [ "${1:-}" = --print-commands ]; then
	for unit in "${units[@]}"; do
		name=${unit#"$library/"}
		echo "$name ${common[*]} ${own_flags[$name]:-$shipped}"
	done
	exit 0
fi

if [ "$lane" = kernel ] && ! clang --version | grep -q clang; then
	echo "libcc_kext_bench: SKIP: the kernel lane needs clang (-mno-implicit-float)"
	exit 77
fi

dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_bench.XXXXXX")}
mkdir -p "$dir/objects"
jobs=$(getconf _NPROCESSORS_ONLN)
running=0
for unit in "${units[@]}"; do
	name=${unit#"$library/"}
	# shellcheck disable=SC2086 # the recorded flags are words
	clang "${common[@]}" ${own_flags[$name]:-$shipped} -c -o "$dir/objects/${name//\//_}.o" "$unit" &
	running=$((running + 1))
	if [ "$running" -ge "$jobs" ]; then
		wait -n
		running=$((running - 1))
	fi
done
while [ "$running" -gt 0 ]; do
	wait -n
	running=$((running - 1))
done

# The harness is not the library: it is built as any program is. In the kernel
# lane it turns the vector code off before the first call.
harness=(clang "${common[@]}" -O2)
[ "$lane" = user ] || harness+=(-DBENCH_NO_ACCEL=1)
build() {
	"${harness[@]}" -o "$dir/bench" \
		"$dir"/objects/*.o "$here"/{bench,publickey}.c "$@"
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

if [ -n "${BENCH_JSON:-}" ]; then
	export LIBCC_KEXT_BENCH_JSON=$BENCH_JSON
fi
if [ "$have_ref" -eq 0 ]; then
	echo "libcc_kext_bench: built without the reference"
fi
"$dir/bench"
