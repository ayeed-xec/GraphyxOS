#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot xnu with /sbin/launchd as process 1: the root is the image that
# `forge image launchd` builds (Tests/images/launchd). The launch daemons in
# /System/Library/LaunchDaemons are started at boot: the old test init runs as
# an ordinary job, com.graphyx.job prints its argv, environment and umask, and
# com.graphyx.throttle exits 3 and is restarted under its ThrottleInterval.
#
#   smoke-launchd.sh [x86_64|arm64]...      (both without an argument)
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-launchd.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-launchd: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout
	local machine=()
	shift
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=600
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=900
		machine=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/launchd-$arch file
	from=$(dirname "$collection")
	for file in "$collection" "$from/launchd.img" "$from/launchd-trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/launchd.img" \
		--trustcache "$from/launchd-trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'launchd: .*spawn failed'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			fail "$arch: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	echo "smoke-launchd: $arch: launchd ran the L1 daemons"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch" \
		'^BSD root: md0,' \
		'^init: begin, process [0-9]+$' \
		'^init: 0 of [0-9]+ programs failed$' \
		'^job: ok argc=3 umask=022 env=merged$' \
		'^job: arg 2 \[two words\]$' \
		'^job: fail argc=2 umask=022 env=\(unset\)$'
done
