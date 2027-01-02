#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The window server on a display (ADR-656, ADR-657): what two programs draw in their
# windows must be on QEMU's screen byte by byte (Tests/boot/display/look.c), also
# after the server was killed and another one took its place. Each architecture does:
#
#   single  the framebuffer the firmware set up, which has one buffer
#   modes   virtio-gpu: buffers that are swapped, and other modes
#   service the window server as launchd's job, of its own user, killed under load
#
#   smoke-windowserver-display.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors, and DISPLAY_PLANS names the
# plans. The kernel collection, windowserver.img, windowserver-service.img and
# trustcache.img are beside each other, as Tools/ci/gates.sh builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE
# name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-windowserver-display.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
# A socket's name is short, so it is not under $BUILD.
SOCKETS=$(mktemp -d /tmp/display.XXXXXX)

fail() {
	echo "smoke-windowserver-display: $*" >&2
	exit 1
}

LOOK=$(mktemp -d "$BUILD/look.XXXXXX")/look
clang -std=gnu11 -O2 -Wall -Wextra -Werror -fuse-ld=lld \
	-I "$ROOT/Kernel/xnu/osfmk/console" -o "$LOOK" "$ROOT/Tests/boot/display/look.c"

# servers LOG: a server that had the display had the driver's buffers to swap. One that
# started while the one before still had it says so, with none, and again when it got it.
servers() {
	local line count=0
	while IFS= read -r line; do
		[[ $line == *"WindowServer: epoch "* ]] || continue
		[[ $line != *"displays: 0, with buffers to swap: 0"* ]] || continue
		[[ $line == *"displays: 1, with buffers to swap: 1"* ]] || return 1
		count=$((count + 1))
	done < <(tr -d '\000\r' <"$1")
	echo "smoke-windowserver-display: $count servers had the display"
	[[ $count -gt 1 ]]
}

# boot ARCH PLAN: one machine, looked at while it runs.
boot() {
	local arch=$1 plan=$2 collection run timeout args device from file image=windowserver.img status=0 runner looker
	local name=windowserver-display-$1-$2 socket=$SOCKETS/$1-$2 machine=(--smp "${BOOT_CPUS:-1}")
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=600
		args="debug=0x4e -v keepsyms=1 serial=3"
		device=VGA
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=900
		args="debug=0x14e -v keepsyms=1 -noprogress ml-timeout-global-scale=20 serial=3"
		device=ramfb
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	[[ $plan = single ]] || device=virtio-gpu-pci
	[[ $plan != service ]] || image=windowserver-service.img
	from=$(dirname "$collection")
	for file in "$collection" "$from/$image" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	# The machine outlives look's time limit, so that look can ask a hung one for its state.
	QEMU_ARGS="-device $device -qmp unix:$socket,server=on,wait=off" \
		bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/$image" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args display=$plan" \
		--out "$BUILD/$name" \
		--timeout "$((timeout + 60))" \
		"${machine[@]}" >"$BUILD/$name.txt" 2>&1 &
	runner=$!
	"$LOOK" pictures "$socket" "$BUILD/$name/serial.log" "$BUILD/$name.ppm" "$timeout" &
	looker=$!
	# The first ends the machine when it is done. A machine that ends before that
	# never comes back.
	wait -n "$runner" "$looker" || true
	if ! kill -0 "$runner" 2>/dev/null && kill -0 "$looker" 2>/dev/null; then
		sleep 2
		kill "$looker" 2>/dev/null || true
	fi
	wait "$looker" || status=$?
	wait "$runner" || true
	[[ $status = 0 ]] || tail -n 3 "$BUILD/$name.txt" >&2
	[[ $status = 0 ]] ||
		fail "$arch: $plan: the screen is not what it must be ($BUILD/$name/serial.log)"
	[[ $plan != service ]] || servers "$BUILD/$name/serial.log" ||
		fail "$arch: a server did not get the display and its buffers ($BUILD/$name/serial.log)"
	echo "smoke-windowserver-display: $arch: $plan: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
read -r -a plans <<<"${DISPLAY_PLANS:-single modes service}"
for arch in "$@"; do
	for plan in "${plans[@]}"; do
		boot "$arch" "$plan"
	done
done
echo "smoke-windowserver-display: the windows are on the screen ($*: ${plans[*]})"
