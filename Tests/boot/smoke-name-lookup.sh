#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# mDNSResponder as the job of launchd (Docs/spec/name-lookup.md): an ordinary user finds
# names of /etc/hosts and a service of this machine through libSystem, a name that nobody
# has is an error and not a wait, and all of it again after the daemon was killed
# (Tests/images/name-lookup/main.c).
#
#   smoke-name-lookup.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# name-lookup.img and trustcache.img are beside each other, as Tools/ci/gates.sh builds
# them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-name-lookup.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-name-lookup: $*" >&2
	exit 1
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/name-lookup-$1 machine=(--smp "${BOOT_CPUS:-1}")
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=600
		args="debug=0x4e serial=3 -v keepsyms=1"
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=900
		args="debug=0x14e serial=3 -v keepsyms=1 -noprogress ml-timeout-global-scale=20"
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/name-lookup.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	log=$out/serial.txt
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/name-lookup.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'names: the end' || true
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^names: ' "$log" || true
	grep -aqE '^names: [0-9]+ checks, 0 failed$' "$log" || {
		tail -n 60 "$log" >&2
		fail "$arch: names were not found as they must be ($out/serial.log)"
	}
	echo "smoke-name-lookup: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-name-lookup: a user finds names ($*)"
