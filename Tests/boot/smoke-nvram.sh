#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# NVRAM variables and the clock (Docs/design/platform-nvram.md, ADR-770). xnu
# boots with Tests/images/nvram as its root, three times on one machine:
#
#   1. the program stores variables, sets the clock and restarts the machine;
#   2. the same QEMU starts again: the variables are there, the clock went on
#      from what it was set to, and the program changes some variables;
#   3. a new QEMU with the same flash, the machine having been off: the
#      variables are as the second start left them.
#
# The machine's clock is started at a time far from the host's, and the kernel's
# time has to be that. No start may sit out a wait for a driver: the time from
# the kernel's start to the first program is bounded, and printed.
#
#   smoke-nvram.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. The root,
# nvram.img, and trustcache.img, which lists what is in it (ADR-165), are beside
# them. BOOT_CPUS (1 without it) is the number of processors.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-nvram.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-nvram: $*" >&2
	exit 1
}

# The kernel's waits for a clock and for NVRAM are 30 s each
# (IOKitInitializeTime); a start that sat one out is later than this.
UPTIME_LIMIT=${NVRAM_UPTIME_LIMIT:-25}

# boot ARCH NAME PLAN CLOCK OPTION...: one QEMU, until the program is done.
boot() {
	local arch=$1 name=$2 plan=$3 clock=$4 collection run timeout args
	local machine=(--smp "${BOOT_CPUS:-1}")
	shift 4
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
		timeout=1200
		machine+=(--cpu cortex-a710)
		args="debug=0x14e serial=3 -v keepsyms=1 -noprogress ml-timeout-global-scale=20"
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/nvram-$arch-$name file seconds
	from=$(dirname "$collection")
	for file in "$collection" "$from/nvram.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	seconds=$(date -u -d "$clock" +%s)
	QEMU_ARGS="-rtc base=$clock" bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/nvram.img" \
		--trustcache "$from/trustcache.img" \
		--vars "$BUILD/$arch-vars.fd" \
		--out "$out" \
		--timeout "$timeout" \
		--boot-args "$args${BOOT_EXTRA:+ $BOOT_EXTRA} nvram=$plan clock=$seconds" \
		"${machine[@]}" \
		"$@" \
		--until 'nvram: done' || fail "$arch, $name: the program did not finish"
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aE '^(nvram|nvram\.c):' "$out/serial.txt" || true
}

# expect ARCH NAME PATTERN...: the serial log holds each pattern, in order.
expect() {
	local arch=$1 name=$2 prev=0 line want
	local text=$BUILD/nvram-$arch-$name/serial.txt
	shift 2
	for want in "$@"; do
		# The first match after the line the pattern before matched.
		line=$(tail -n "+$((prev + 1))" "$text" | grep -anE "$want" | head -n 1 | cut -d: -f1 || true)
		[[ -n "$line" ]] || fail "$arch, $name: the serial log lacks (or has out of order): $want"
		prev=$((prev + line))
	done
	! grep -aE '^nvram: [0-9]+ checks, [1-9][0-9]* failed$' "$text" >&2 ||
		fail "$arch, $name: a check failed"
	# Every start of the kernel in this log reached the first program in time.
	# A counter that ran on through the restart (arm64 under QEMU) is counted
	# from the restart.
	local count=0 line uptime ms since=0
	while read -r line; do
		uptime=${line##* }
		ms=$((10#${uptime%%.*} * 1000 + 10#${uptime##*.}))
		if [[ "$line" == *restart* ]]; then
			since=$ms
			continue
		fi
		[[ "$ms" -ge "$since" ]] || since=0
		ms=$((ms - since))
		count=$((count + 1))
		uptime=$(printf '%d.%03d' $((ms / 1000)) $((ms % 1000)))
		echo "smoke-nvram: $arch, $name: the first program started $uptime s after the kernel"
		[[ "$ms" -lt $((UPTIME_LIMIT * 1000)) ]] ||
			fail "$arch, $name: the first program started $uptime s after the kernel: a wait was sat out"
	done < <(grep -aoE '^nvram: uptime at the (first program|restart) [0-9]+\.[0-9]{3}' "$text")
	[[ "$count" -gt 0 ]] || fail "$arch, $name: no uptime in the serial log"
	# The network stack says "Waiting for all ... threads" at every start and
	# does not wait; any other line about waiting is a resource nobody published.
	! grep -ai 'waiting' "$text" | grep -avE '^(dlil_init|ifnet_attach): Waiting for all ' >&2 ||
		fail "$arch, $name: the kernel waited for something"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	[[ ! -e "$BUILD/$arch-vars.fd" ]] || fail "$BUILD/$arch-vars.fd is there already: use a new BOOT_BUILD_DIR"
	boot "$arch" store store 2031-03-04T05:06:07 --may-restart
	expect "$arch" store \
		'^nvram: the first start$' \
		'^nvram: [0-9]+ checks, 0 failed$' \
		'^nvram: restarting$' \
		'^nvram: the start after the restart$' \
		'^nvram: [0-9]+ checks, 0 failed$' \
		'^nvram: done$'
	boot "$arch" check check 2029-11-12T13:14:15
	expect "$arch" check \
		'^nvram: a start after the machine was off$' \
		'^nvram: [0-9]+ checks, 0 failed$' \
		'^nvram: done$'
	# x86_64 without the firmware's services (the loader withholds them when
	# asked, or when the firmware does not describe its runtime pages): NVRAM
	# is there without a wait, says it keeps nothing, and keeps nothing.
	if [[ "$arch" == x86_64 ]]; then
		BOOT_EXTRA=efi-runtime=0 boot "$arch" volatile volatile 2030-01-02T03:04:05
		expect "$arch" volatile \
			'^LOADER runtime services withheld: efi-runtime=0$' \
			'EFINVRAM: .*kept in memory and lost at the next restart' \
			"^nvram: a start without the firmware's services\$" \
			'^nvram: [0-9]+ checks, 0 failed$' \
			'^nvram: done$'
		BOOT_EXTRA=efi-runtime=0 boot "$arch" after volatile-after 2030-01-02T03:04:05
		expect "$arch" after \
			"^nvram: the start after one without the firmware's services\$" \
			'^nvram: [0-9]+ checks, 0 failed$' \
			'^nvram: done$'
	fi
done
echo "smoke-nvram: variables and the clock outlast a restart ($*)"
