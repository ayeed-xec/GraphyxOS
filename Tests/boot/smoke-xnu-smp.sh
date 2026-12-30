#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# x86_64 xnu on more than one processor (ADR-378). /bin/stress runs on 1, 2, 4 and
# 8 of them, and on 4 again SMP_REPEATS times (20; CI sets 3), because a race does
# not show every time. Then the programs of smoke-userland.sh all run on 4.
#
#   smoke-xnu-smp.sh      (arm64 has one processor yet, ADR-379)
#
# XNU_KERNELCACHE names the kernel collection; userland.img and trustcache.img are
# beside it.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR/smp
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-smp.XXXXXX")
fi
REPEATS=${SMP_REPEATS:-20}

fail() {
	echo "smoke-xnu-smp: $*" >&2
	exit 1
}

collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
from=$(dirname "$collection")
for file in "$collection" "$from/userland.img" "$from/trustcache.img"; do
	[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
done

# stress CPUS TAG: boot into /bin/stress. The log has to hold each pattern, in order.
stress() {
	local cpus=$1 out=$BUILD/$2 log line want prev=0
	bash "$ROOT/Boot/run-xnu.sh" \
		--kernel "$collection" \
		--ramdisk "$from/userland.img" \
		--trustcache "$from/trustcache.img" \
		--smp "$cpus" \
		--out "$out" \
		--boot-args 'debug=0x4e serial=3 -v keepsyms=1 stress' \
		--timeout 600 \
		--until 'initproc failed to start'
	log=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^stress' "$log" || true
	# init is process 1, so xnu panics when it ends. Any other panic is a failure.
	if grep -aE 'panic\(cpu' "$log" | grep -avF 'initproc failed to start' >&2; then
		fail "$cpus processors: xnu panicked"
	fi
	# hw.activecpu says that every processor runs. The kernel's "Started cpu" lines do not
	# do for that: kprintf writes them past the console buffer that printf uses, so the
	# output of another processor can land inside one. They are shown when a boot fails.
	for want in "ACPIPlatform: $cpus processors\$" \
		'^BSD root: md0,' \
		"^stress: hw\\.ncpu=$cpus hw\\.activecpu=$cpus\$" \
		'^stress: [0-9]+ checks, 0 failed$' \
		'^init: 0 of 1 programs failed$' \
		'initproc failed to start .*\(signal 0, exit status 42 \)$'; do
		line=$(grep -anE "$want" "$log" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			grep -anEi 'cpu|processor' "$log" | tail -n 60 >&2 || true
			fail "$cpus processors: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	line=$(grep -aE '^stress: speed-up [0-9]+%' "$log" || true)
	[[ $line =~ speed-up\ ([0-9]+)% ]] || fail "$cpus processors: no speed-up line"
	# Programs run on more than one processor, not only the kernel.
	if [[ $cpus == 4 && $(nproc) -ge 4 && ${BASH_REMATCH[1]} -lt 125 ]]; then
		fail "4 processors do the work of ${BASH_REMATCH[1]}% of one"
	fi
}

for cpus in 1 2 4 8; do
	stress "$cpus" "$cpus"
done
for ((repeat = 1; repeat <= REPEATS; repeat++)); do
	stress 4 "4-again-$repeat"
done
BOOT_BUILD_DIR=$BUILD USERLAND_CPUS=4 bash "$ROOT/Tests/boot/smoke-userland.sh" x86_64
echo "smoke-xnu-smp: 1, 2, 4 and 8 processors, and 4 of them $REPEATS more times"
