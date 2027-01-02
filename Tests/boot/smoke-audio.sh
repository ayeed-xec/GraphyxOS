#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sound on the kernel (ADR-1260): launchd starts coreaudiod when a program asks for it, and
# programs play through CoreAudio.framework on cards that exist only in the test
# (Tests/images/audio). Each program's sound must reach the card with its frames in order,
# while another one hangs, after strange messages, after the service was killed, and on the
# next card when one is pulled out. Who is not at the screen must not be heard. The times
# that it prints are not judged: QEMU's are no machine's.
#
#   smoke-audio.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors. The kernel collection,
# audio.img and trustcache.img are beside each other, as Tools/ci/gates.sh
# builds them; XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the collections.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-audio.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
ENOUGH=4800 # frames, a tenth of a second

fail() {
	echo "smoke-audio: $*" >&2
	exit 1
}

# heard LOG: what the cards say of each program.
heard() {
	local line program length status=0
	local -A longest=()
	while read -r line; do
		[[ $line =~ card\ [AB]:\ program\ ([0-9]+):\ ([0-9]+)\ frames\ in\ order ]] || continue
		program=${BASH_REMATCH[1]}
		length=${BASH_REMATCH[2]}
		[[ $length -le ${longest[$program]:-0} ]] || longest[$program]=$length
	done <"$1"
	for program in 1 3 4 5 6 8 9 10 11; do
		echo "smoke-audio: program $program: ${longest[$program]:-0} frames in order"
		[[ ${longest[$program]:-0} -ge $ENOUGH ]] || status=1
	done
	# Nobody else: not program 2, whose user is not at the screen.
	[[ ${#longest[@]} -eq 9 ]] || status=1
	return "$status"
}

boot() {
	local arch=$1 collection run timeout args from file log
	local out=$BUILD/audio-$arch machine=(--smp "${BOOT_CPUS:-1}")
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
	for file in "$collection" "$from/audio.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/audio.img" \
		--trustcache "$from/trustcache.img" \
		--boot-args "$args" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'audio: done' >"$BUILD/audio-$arch.txt" 2>&1 || {
		tail -n 20 "$BUILD/audio-$arch.txt" >&2
		fail "$arch: it did not come to its end ($out/serial.log)"
	}
	log=$out/serial.txt
	bash "$ROOT/Tests/boot/serial-text.sh" "$out/serial.log" >"$log"
	grep -aE '^audio: |^card |^coreaudiod: ' "$log" || true
	grep -aqE '^audio: [0-9]+ checks, 0 failed$' "$log" ||
		fail "$arch: checks failed ($log)"
	heard "$log" || fail "$arch: the cards did not hear what they should ($log)"
	echo "smoke-audio: $arch: ok"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
echo "smoke-audio: programs are heard ($*)"
