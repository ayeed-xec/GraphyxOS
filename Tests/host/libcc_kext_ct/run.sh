#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# dudect-style timing measurements for the libcc_kext primitives that
# Docs/design/LIBCC_KEXT-CONSTANT-TIME.md flags as variable-time: AES and DES
# block functions, CMAC, CBC-CS3, ccrng_uniform and the DER decoder.
# Host-only: it compiles the library for this machine and times it here, so
# the numbers say something about this host's build, not about every target.
#
# The library is compiled as it is shipped (ADR-762), since whether code runs in
# constant time is a property of the compiled code: with the recorded flags of
# libcorecrypto, and then, under clang, with those of libcc_kext and the vector
# code off, as the kernel runs it (Tests/host/libcc_kext_bench/shipped-flags.sh).
# With -Os, which was shipped while this suite was built with -O2, ecdh_p256 and
# ecdh_p384 reported a signal that neither lane reports now.
#
#   run.sh                    build and run both lanes
#   run.sh --print-commands   one line a unit, its path and compile flags, for
#                             the lane BENCH_LANE names (Tests/toolchain/shipped-flags)
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
library="$root/Kernel/libcc_kext"
# shellcheck source=Tests/host/libcc_kext_bench/shipped-flags.sh
. "$root/Tests/host/libcc_kext_bench/shipped-flags.sh"

common=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion -I"$library/include")

if [ "${1:-}" = --print-commands ]; then
	shipped_load "${BENCH_LANE:-user}"
	shipped_commands "${common[@]}"
	exit 0
fi

dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ct.XXXXXX")}
mkdir -p "$dir"

for lane in user kernel; do
	status=0
	shipped_load "$lane" || status=$?
	if [ "$status" -eq 77 ] || ! shipped_lane_builds "$lane"; then
		echo "libcc_kext_ct: $lane lane: SKIP: not built by this compiler or for this machine"
		# Without the first lane nothing was measured at all.
		[ "$lane" != user ] || exit 77
		continue
	fi
	[ "$status" -eq 0 ] || exit "$status"
	echo "libcc_kext_ct: $lane lane"
	shipped_compile "$dir/$lane" "${common[@]}"
	clang "${common[@]}" -O2 -o "$dir/ct-$lane" "$dir/$lane"/*.o "$root/Tests/host/libcc_kext_ct/ct.c" -lm
	if [ "$lane" = kernel ]; then
		CC_NO_ACCEL=1 "$dir/ct-$lane"
	else
		"$dir/ct-$lane"
	fi
done
