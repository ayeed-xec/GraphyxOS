#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# IOGraphicsFamily with our framebuffer drivers (ADR-610 to ADR-616). A program opens
# the display, lists the modes and draws known pictures; QEMU's screenshots must
# have them byte by byte (Tests/boot/display/look.c). Each architecture does:
#
#   single  the framebuffer the firmware set up (GOPFramebuffer)
#   modes   virtio-gpu: other modes, swapped buffers, a client that dies
#   text    virtio-gpu without a serial console: the kernel's text scrolls
#   panic   virtio-gpu without a serial console: the panic is on the screen
#   change  the same while a program changes the mode over and over
#
#   smoke-display.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors.
# When a picture is wrong or never comes, look.c leaves serial-messages.txt, what the
# kernel said, and serial-registers.txt beside serial.log: without a serial console
# the log has nothing of it. Tools/ci/boot-group.sh shows and keeps serial*.
# DISPLAY_PLANS names other plans; "speed" times a frame of 1920 x 1080. The kernel
# collection, display.img and trustcache.img are beside each other, as
# Tools/ci/gates.sh builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the
# collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-display.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
# A socket's name is short, so it is not under $BUILD.
SOCKETS=$(mktemp -d /tmp/display.XXXXXX)

fail() {
	echo "smoke-display: $*" >&2
	exit 1
}

LOOK=$(mktemp -d "$BUILD/look.XXXXXX")/look
clang -std=gnu11 -O2 -Wall -Wextra -Werror -fuse-ld=lld \
	-I "$ROOT/Kernel/xnu/osfmk/console" -o "$LOOK" "$ROOT/Tests/boot/display/look.c"

# pointer TRACE: shown, moved and hidden again, in this order, at the places that
# Tests/images/display/display.c gives.
pointer() {
	local line step=0 shown='x 301, y 207, update, res 0x[1-9a-f]' hidden='update, res 0x0$'
	while IFS= read -r line; do
		line=${line%$'\r'}
		case $step in
		0) [[ ! $line =~ $shown ]] || step=1 ;;
		1) [[ $line != *"x 643, y 411, move"* ]] || step=2 ;;
		2) [[ ! $line =~ $hidden ]] || step=3 ;;
		esac
	done <"$1"
	[[ $step = 3 ]]
}

# boot ARCH PLAN: one machine, looked at while it runs.
boot() {
	local arch=$1 plan=$2 collection run timeout args device from file look status=0 runner looker trace=
	local out=$BUILD/display-$arch-$plan socket=$SOCKETS/$arch-$plan machine=(--smp "${BOOT_CPUS:-1}") last=()
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=400
		args="debug=0x4e -v keepsyms=1"
		device=VGA
		last=("Kernel version:" "System shutdown begun: NO")
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=600
		args="debug=0x14e -v keepsyms=1 -noprogress ml-timeout-global-scale=20"
		device=ramfb
		last=("Panicked task " "Stackshot Succeeded")
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	[[ $plan = single ]] || device=virtio-gpu-pci
	[[ $plan = text || $plan = panic || $plan = change ]] || args="$args serial=3"
	from=$(dirname "$collection")
	for file in "$collection" "$from/display.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	[[ $plan != modes ]] || trace="-trace virtio_gpu_update_cursor"
	QEMU_ARGS="-device $device $trace -qmp unix:$socket,server=on,wait=off" \
		bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/display.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args display=$plan" \
		--out "$out" \
		--timeout $((timeout + 60)) \
		"${machine[@]}" >"$BUILD/display-$arch-$plan.txt" 2>&1 &
	runner=$!
	look=(pictures "$socket" "$out/serial.log" "$BUILD/display-$arch-$plan.ppm" "$timeout")
	if [[ $plan = panic || $plan = change ]]; then
		look[0]=panic
		# The first lines have moved off the screen by the end of the report.
		look+=("${last[@]}")
	elif [[ $plan = text ]]; then
		look[0]=text
		look+=("display: line 180 of 200" "display: line 200 of 200")
	fi
	# It gives up first, so that the machine is still there to be asked why.
	"$LOOK" "${look[@]}" &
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
	if [[ $status != 0 ]]; then
		tail -n 3 "$BUILD/display-$arch-$plan.txt" >&2
		echo "smoke-display: $arch: $plan: the end of the serial log:" >&2
		tail -n 120 "$out/serial.log" >&2 || true
	fi
	[[ $status = 0 ]] || fail "$arch: $plan: the screen is not what it must be ($out/serial.log)"
	[[ $plan != modes ]] || pointer "$BUILD/display-$arch-$plan.txt" ||
		fail "$arch: the pointer is not where the program put it ($BUILD/display-$arch-$plan.txt)"
	echo "smoke-display: $arch: $plan: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
read -r -a plans <<<"${DISPLAY_PLANS:-single modes text panic change}"
for arch in "$@"; do
	for plan in "${plans[@]}"; do
		boot "$arch" "$plan"
	done
done
echo "smoke-display: the pictures are on the screen ($*: ${plans[*]})"
