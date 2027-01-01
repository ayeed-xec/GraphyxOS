#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The window server's transport on the kernel (ADR-650 to ADR-655): a server and
# programs with windows in processes of their own, joined by Mach messages
# (Tests/images/windowserver). The script of Tests/host/skylight_joined must end
# with the same picture as on a host, also when the server is killed at any
# moment; the server must have nothing left of a program that was killed, and must
# live through what a hostile one sends. The times it prints are not judged:
# QEMU's are no machine's.
#
#   smoke-windowserver.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# windowserver.img and trustcache.img are beside each other, as Tools/ci/gates.sh
# builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-windowserver.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-windowserver: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/windowserver-$arch machine=(--smp "${BOOT_CPUS:-1}")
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
	for file in "$collection" "$from/windowserver.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/windowserver.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'windowserver: done' >"$BUILD/windowserver-$arch.txt" 2>&1 || {
		tail -n 20 "$BUILD/windowserver-$arch.txt" >&2
		fail "$arch: it did not come to its end ($out/serial.log)"
	}
	log=$out/serial.txt
	bash "$ROOT/Tests/boot/serial-text.sh" "$out/serial.log" >"$log"
	grep -aE '^windowserver: |: failed: ' "$log" || true
	grep -aqE '^windowserver: [0-9]+ checks, 0 failed$' "$log" ||
		fail "$arch: checks failed ($log)"
	echo "smoke-windowserver: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-windowserver: a window server lost and found ($*)"
