#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# File events on the kernel (ADR-1111): fseventsd as a job of launchd that the first
# message starts, and its clients (Tests/images/fsevents). Each must hear of the changes of
# its directories and of no directory that its user may not look into; a stopped client and
# a hostile one must cost the others nothing; and event numbers must not go back when the
# daemon is killed. The times it prints are not judged: QEMU's are no machine's.
#
#   smoke-fsevents.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# fsevents.img and trustcache.img are beside each other, as Tools/ci/gates.sh
# builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-fsevents.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-fsevents: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/fsevents-$arch machine=(--smp "${BOOT_CPUS:-1}")
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=1200
		args="debug=0x4e -v keepsyms=1 serial=3"
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=1500
		args="debug=0x14e -v keepsyms=1 -noprogress ml-timeout-global-scale=20 serial=3"
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/fsevents.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/fsevents.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'fsevents: done' >"$BUILD/fsevents-$arch.txt" 2>&1 || {
		tail -n 20 "$BUILD/fsevents-$arch.txt" >&2
		fail "$arch: it did not come to its end ($out/serial.log)"
	}
	log=$out/serial.txt
	bash "$ROOT/Tests/boot/serial-text.sh" "$out/serial.log" >"$log"
	grep -aE '^fsevents: |: failed: ' "$log" || true
	grep -aqE '^fsevents: [0-9]+ checks, 0 failed$' "$log" ||
		fail "$arch: checks failed ($log)"
	echo "smoke-fsevents: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-fsevents: every client heard of its directories ($*)"
