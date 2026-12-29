#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot the userland image on 1, 2, 4 and 8 x86_64 processors and check that
# hw.ncpu and hw.activecpu name the processors, that /bin/stress finishes with
# no wrong result, and that the 4-processor boot repeats without a hang or a
# panic. Prints the speed-up of the stress program from 1 to 4 processors.
#
#   smoke-xnu-smp.sh      (x86_64 only; arm64 is a later PR, ADR-379)
#
# SMP_REPEATS (default 20 for local runs; CI sets 3) is how many times the
# 4-processor boot runs. The stress program runs only when the boot-args
# hold the "stress" token, which this smoke passes.
# run-xnu.sh boots QEMU with -accel tcg,thread=multi so the guest processors
# run on several host threads; with one emulator thread most races stay hidden.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-smp.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

REPEATS=${SMP_REPEATS:-20}

fail() {
	echo "smoke-xnu-smp: $*" >&2
	exit 1
}

command -v qemu-system-x86_64 >/dev/null 2>&1 || fail "qemu-system-x86_64 not installed"
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
[[ -f "$OVMF_DIR/OVMF_CODE.fd" || -f "$OVMF_DIR/OVMF_CODE_4M.fd" ]] ||
	fail "no OVMF firmware in $OVMF_DIR (ovmf package not installed yet)"

collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
from=$(dirname "$collection")
for file in "$collection" "$from/userland.img" "$from/trustcache.img"; do
	[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
done

# boot CPUS TAG: boot the image with CPUS processors and check the log.
# Leaves LOG and ELAPSED (the stress program's milliseconds) for the caller.
boot() {
	local cpus=$1 tag=$2 out=$BUILD/smp-$2 want line prev=0
	bash "$ROOT/Boot/run-xnu.sh" \
		--kernel "$collection" \
		--ramdisk "$from/userland.img" \
		--trustcache "$from/trustcache.img" \
		--smp "$cpus" \
		--out "$out" \
		--ovmf-dir "$OVMF_DIR" \
		--boot-args 'debug=0x4e serial=3 -v keepsyms=1 stress' \
		--timeout 1500 \
		--until 'initproc failed to start'
	LOG=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$LOG"
	grep -aE '^[a-z-]+: .*(FAILED|failed:)|^dyld' "$LOG" >&2 || true
	if grep -aqE 'panic\(.*\)|Failed to start CPU' "$LOG"; then
		fail "$tag: xnu panicked or a CPU did not start"
	fi
	for want in '^BSD root: md0,' \
		"^stress: hw\\.ncpu=$cpus hw\\.activecpu=$cpus$" \
		'^stress: [0-9]+ checks, 0 failed$' \
		'^init: stress exited with 0$' \
		'^init: 0 of 18 programs failed$' \
		'initproc failed to start .*\(signal 0, exit status 42 \)$'; do
		line=$(grep -anE "$want" "$LOG" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			fail "$tag: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	ELAPSED=$(grep -aE "^stress: $cpus cpus, " "$LOG" | head -n 1 | sed -nE 's/.*, ([0-9]+) ms$/\1/p')
	[[ $ELAPSED =~ ^[0-9]+$ ]] || fail "$tag: no stress timing line"
	echo "smoke-xnu-smp: $tag: hw.ncpu=$cpus, stress ${ELAPSED} ms"
}

one_ms=0
four_ms=0
for cpus in 1 2 4 8; do
	boot "$cpus" "$cpus"
	case $cpus in
	1) one_ms=$ELAPSED ;;
	4) four_ms=$ELAPSED ;;
	esac
done

for repeat in $(seq 1 "$REPEATS"); do
	boot 4 "repeat-$repeat"
	rm -rf "$BUILD/smp-repeat-$repeat"
done

speedup=$(awk -v one="$one_ms" -v four="$four_ms" \
	'BEGIN { if (four > 0) printf "%.2fx", one / four; else print "n/a" }')
echo "smoke-xnu-smp: stress took ${one_ms} ms on 1 cpu and ${four_ms} ms on 4 cpus, speed-up $speedup"
echo "smoke-xnu-smp: 1, 2, 4 and 8 cpus ran, and the 4-cpu stress boot repeated $REPEATS times"
