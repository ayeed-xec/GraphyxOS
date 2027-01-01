#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A keyboard and a mouse on a USB controller (ADR-634). This script types on them,
# moves the mouse and pulls the plug of the keyboard while it types, in a port of the
# controller and in one of a hub by turns; a program in the system says what it read, and every key has to be there in order
# (Tests/images/input/usb.c).
#
#   smoke-usb.sh [x86_64|arm64]...      (both without an argument)
#
# USB_EVENTS (20000, which is 10,000 keys) and USB_PLUGS (40) say how much. BOOT_CPUS
# (1 without it) is the number of processors. The kernel collection, input.img and
# trustcache.img are beside each other, as Tools/ci/gates.sh builds them;
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-usb.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
EVENTS=${USB_EVENTS:-20000}
PLUGS=${USB_PLUGS:-40}
# The program answers for each STEP events, and two steps are all that a keyboard of
# QEMU keeps.
STEP=8

fail() {
	echo "smoke-usb: $*" >&2
	exit 1
}
((EVENTS % STEP == 0 && EVENTS >= 2 * STEP)) || fail "USB_EVENTS is a multiple of $STEP"

# keys FROM: the next STEP key events, the letters in order, each down and then up.
keys() {
	local letters=abcdefghijklmnopqrstuvwxyz list='' at down
	for ((at = $1; at < $1 + STEP; at++)); do
		down=true
		((at % 2 == 0)) || down=false
		list+=",{\"type\":\"key\",\"data\":{\"down\":$down,\"key\":{\"type\":\"qcode\",\"data\":\"${letters:at / 2 % 26:1}\"}}}"
	done
	echo "{\"execute\":\"input-send-event\",\"arguments\":{\"events\":[${list:1}]}}" >&"$QMP"
}

move() {
	echo '{"execute":"input-send-event","arguments":{"events":[{"type":"rel","data":{"axis":"x","value":3}},{"type":"rel","data":{"axis":"y","value":-2}}]}}' >&"$QMP"
}

# The other end of the cable: what the program says on the console decides what comes next.
drive() {
	local line port sent=0
	while IFS= read -r line; do
		line=${line//$'\r'/}
		case $line in
		'usb: listening to '*)
			echo '{"execute":"qmp_capabilities"}' >&"$QMP"
			for sent in 0 "$STEP"; do
				keys "$sent"
				move
			done
			sent=$((2 * STEP))
			;;
		'usb: read '*)
			((sent < EVENTS)) || continue
			keys "$sent"
			move
			sent=$((sent + STEP))
			;;
		'usb: pull plug '*)
			keys 0
			echo '{"execute":"device_del","arguments":{"id":"keyboard"}}' >&"$QMP"
			;;
		'usb: put back plug '*)
			port=1
			((${line##* } % 2 == 1)) || port=3.2
			echo "{\"execute\":\"device_add\",\"arguments\":{\"driver\":\"usb-kbd\",\"bus\":\"usb.0\",\"port\":\"$port\",\"id\":\"keyboard\"}}" >&"$QMP"
			;;
		'usb: plugged in '*) keys 0 ;;
		'usb: done') return ;;
		esac
	done
}

# boot ARCH: every check of the program passes.
boot() {
	local arch=$1 collection run timeout machine=(--smp "${BOOT_CPUS:-1}")
	local from out=$BUILD/usb-$arch file args want machine_id reader
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=900
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=900
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/input.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	args=$(grep -m1 '^BOOT_ARGS=' "$ROOT/Boot/$run")
	args=${args#BOOT_ARGS=\"}
	mkfifo "$BUILD/qmp-$arch.in" "$BUILD/qmp-$arch.out"
	exec {QMP}<>"$BUILD/qmp-$arch.in"
	cat "$BUILD/qmp-$arch.out" >"$BUILD/qmp-$arch.log" &
	reader=$!
	QEMU_ARGS="-device qemu-xhci,id=usb -device usb-kbd,bus=usb.0,port=1,id=keyboard -device usb-mouse,bus=usb.0,port=2,id=mouse -device usb-hub,bus=usb.0,port=3 -chardev pipe,id=qmp,path=$BUILD/qmp-$arch -mon chardev=qmp,mode=control" \
		bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/input.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		--boot-args "${args%\"} usb=$EVENTS,$PLUGS" \
		"${machine[@]}" \
		--until 'usb: done' &
	machine_id=$!
	until [[ -f "$out/serial.log" ]]; do
		kill -0 "$machine_id" 2>/dev/null || fail "$arch: the machine did not start"
		sleep 0.2
	done
	# A filter in between would keep the lines until it has a block of them; read leaves out
	# the zero bytes of the log by itself.
	drive < <(tail -n +1 -s 0.02 -f --pid="$machine_id" "$out/serial.log") 2>/dev/null
	wait "$machine_id" || fail "$arch: the program did not come to its end ($out/serial.log)"
	exec {QMP}>&-
	wait "$reader" || true
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	if grep -aE '^(input|usb)\.c:[0-9]+: failed' "$out/serial.txt" >&2; then
		fail "$arch: a check failed ($out/serial.log)"
	fi
	for want in "^usb: $EVENTS key events in order, " '^usb: [1-9][0-9]* checks, 0 failed$'; do
		grep -aqE "$want" "$out/serial.txt" || fail "$arch: the serial log lacks: $want"
	done
	grep -a '^usb: microseconds' "$out/serial.txt"
	echo "smoke-usb: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-usb: every key arrives in order, and every plug can be pulled ($*)"
