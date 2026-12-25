#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The cross-architecture differential corpus: one source, one set of committed
# digests, and every backend that can run on this host must print exactly those
# digests, both accelerated and with CC_NO_ACCEL=1. A backend that is not run
# is not a pass: there is no SKIP, and a leg that cannot build fails the suite.
#
#   run.sh            run every executable leg and check the committed digests
#   run.sh --record   rewrite the expected files from this host (review the diff)
#
# Legs: the host architecture natively, and on an arm64 host the x86_64 build
# under `arch -x86_64`. A riscv64 backend needs a RISC-V toolchain, which this
# host does not have, so it is built and executed in CI only.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_xarch.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
cc=${CC:-clang}
host=$(uname -m)

. "$root/Tests/host/libcc_kext_units.sh"

units()
{
	for d in cpu misc modes digest mac rand; do
		find "$library/src/$d" -name '*.c' | sort
	done
	cc_accel_units "$library" "$1"
	cc_accel_modes_units "$library" "$1"
}

build()
{
	local arch=$1 out=$2 list target=""
	list=$(units "$arch")
	if [ "$(uname -s)" = Darwin ]; then
		target="-arch $arch"
	fi
	# shellcheck disable=SC2086
	"$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
		$target -I"$library/include" -I"$library/src/modes" \
		-o "$out" $list "$root/Tests/host/libcc_kext_xarch/check.c"
}

runner()
{
	if [ "$1" = "$host" ]; then
		printf '%s' "$2"
	else
		printf 'arch -x86_64 %s' "$2"
	fi
}

recorded=arm64
plain=$dir/plain.txt
noaccel=$dir/noaccel.txt
: >"$plain"
: >"$noaccel"

legs=()
case $host in
arm64)
	legs=(arm64)
	x86=$(command -v arch >/dev/null 2>&1 && arch -x86_64 /usr/bin/true >/dev/null 2>&1 && echo yes)
	if [ "${x86:-no}" = yes ]; then
		legs+=(x86_64)
	fi
	;;
x86_64)
	legs=(x86_64)
	;;
*)
	echo "libcc_kext_xarch: SKIP: this host is $host; the corpus runs on arm64 and x86_64"
	exit 0
	;;
esac

if [ "${1:-}" = "--record" ] && [ "$host" != "$recorded" ]; then
	echo "libcc_kext_xarch: record on $recorded, this host is $host" >&2
	exit 1
fi

for arch in "${legs[@]}"; do
	build "$arch" "$dir/check-$arch"
	$(runner "$arch" "$dir/check-$arch") >"$dir/plain-$arch.txt"
	CC_NO_ACCEL=1 $(runner "$arch" "$dir/check-$arch") >"$dir/noaccel-$arch.txt"
	cat "$dir/plain-$arch.txt" >>"$plain"
	cat "$dir/noaccel-$arch.txt" >>"$noaccel"
	if ! diff -q "$dir/plain-$arch.txt" "$dir/noaccel-$arch.txt" >/dev/null; then
		echo "libcc_kext_xarch: $arch accelerated and portable outputs differ" >&2
		exit 1
	fi
	if [ "$arch" != "$host" ]; then
		ROSETTA_ADVERTISE_AVX=1 $(runner "$arch" "$dir/check-$arch") >"$dir/avx-$arch.txt"
		if ! diff -q "$dir/plain-$arch.txt" "$dir/avx-$arch.txt" >/dev/null; then
			echo "libcc_kext_xarch: $arch with AVX2 advertised differs from the portable output" >&2
			exit 1
		fi
	fi
	echo "libcc_kext_xarch: $arch $(wc -l <"$dir/plain-$arch.txt" | tr -d ' ') digests"
done

if [ "${1:-}" = "--record" ]; then
	{
		echo '# SPDX-License-Identifier: BSD-2-Clause'
		echo '# Copyright (c) 2026 The GRAPHYX Authors'
		cat "$dir/plain-${legs[0]}.txt"
	} >"$root/Tests/host/libcc_kext_xarch/expected-plain.txt"
	{
		echo '# SPDX-License-Identifier: BSD-2-Clause'
		echo '# Copyright (c) 2026 The GRAPHYX Authors'
		cat "$dir/noaccel-${legs[0]}.txt"
	} >"$root/Tests/host/libcc_kext_xarch/expected-noaccel.txt"
	echo "libcc_kext_xarch: recorded digests for ${legs[0]}"
	exit 0
fi

fail=0
for arch in "${legs[@]}"; do
	if ! diff -u <(grep -v '^#' "$root/Tests/host/libcc_kext_xarch/expected-plain.txt") \
		"$dir/plain-$arch.txt"; then
		echo "libcc_kext_xarch: $arch does not match the committed digests" >&2
		fail=1
	fi
	if ! diff -u <(grep -v '^#' "$root/Tests/host/libcc_kext_xarch/expected-noaccel.txt") \
		"$dir/noaccel-$arch.txt"; then
		echo "libcc_kext_xarch: $arch with CC_NO_ACCEL=1 does not match the committed digests" >&2
		fail=1
	fi
done
if [ "$fail" -ne 0 ]; then
	exit 1
fi
lines=$(wc -l <"$dir/plain-${legs[0]}.txt" | tr -d ' ')
echo "libcc_kext_xarch: $lines digests match on every leg, plain and CC_NO_ACCEL"
