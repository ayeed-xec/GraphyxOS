#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot xnu into a root with open-source programs that Homebrew built for macOS
# (ADR-1091): process 1, Tests/images/programs/init.c, gives each program an input and
# compares what it writes and its exit status with what its source says they have to be.
#
#   REAL_PROGRAMS=<directory> smoke-programs.sh [x86_64|arm64]...   (both without an argument)
#
# The programs are not ours to store: without REAL_PROGRAMS the test is a SKIP, exit 77.
# Who runs it downloads the bottles that Tests/programs/packages.toml pins, and
# Tests/programs/install.py checks each digest and installs them into the directory that
# REAL_PROGRAMS names. The kernel parts of Tools/ci/gates.sh then make the volume:
#
#   python3 Tests/programs/install.py <bottles> <directory>
#   REAL_PROGRAMS=<directory> Tools/ci/gates.sh <stage-1 directory> <range> kernel-arm64
#
# The programs run because the trust cache of this test lists them, and not by the rule
# for programs that others signed.
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections; programs.img,
# programs.cases (how many cases it has) and trustcache.img are beside them.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)

fail() {
	echo "smoke-programs: $*" >&2
	exit 1
}

if [[ ! -d "${REAL_PROGRAMS:-}" ]]; then
	echo "smoke-programs: SKIP: REAL_PROGRAMS names no directory with the programs"
	exit 77
fi
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-programs.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

boot() {
	local arch=$1 collection run cpu from file count out=$BUILD/programs-$1
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		cpu=Skylake-Client,+sha-ni
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		cpu=cortex-a710
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/programs.img" "$from/programs.cases" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it when REAL_PROGRAMS is set)"
	done
	read -r count <"$from/programs.cases"
	[[ "$count" =~ ^[1-9][0-9]*$ ]] || fail "$from/programs.cases holds no number of cases"
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/programs.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout 900 \
		--cpu "$cpu" \
		--until 'initproc failed to start'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aE '^programs: |^dyld' "$out/serial.txt" || true
	grep -qaxF "programs: begin, $count cases" "$out/serial.txt" ||
		fail "$arch: process 1 did not find the $count cases"
	grep -qaxF "programs: $count of $count cases passed" "$out/serial.txt" ||
		fail "$arch: not all of the $count cases passed"
	grep -qaE 'initproc failed to start .*\(signal 0, exit status 42 \)$' "$out/serial.txt" ||
		fail "$arch: process 1 did not end with status 42"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-programs: programs that Homebrew built ran on xnu ($*)"
