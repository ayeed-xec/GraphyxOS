#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# xnu on more than one processor (ADR-378, ADR-579). /bin/stress runs on 1, 2, 4 and
# 8 of them, and on 4 again SMP_REPEATS times (20; CI sets 3), because a race does
# not show every time. Then the programs of smoke-userland.sh all run on 4.
#
#   smoke-xnu-smp.sh [x86_64|arm64]...      (both without an argument)
#
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections;
# userland.img and trustcache.img are beside them.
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

# stress ARCH CPUS TAG: boot into /bin/stress. The log has to hold each pattern, in order.
stress() {
	local arch=$1 cpus=$2 out=$BUILD/$1-$3 log line want prev=0
	local collection run from file found machine=()
	local boot_args='debug=0x4e serial=3 -v keepsyms=1'
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		found="ACPIPlatform: $cpus processors\$"
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		found="VIRTBOARD board, $cpus CPU node\\(s\\)"
		# As in smoke-userland.sh, and run-xnu-arm64.sh.
		machine=(--cpu cortex-a710)
		boot_args+=' -noprogress ml-timeout-global-scale=20'
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	from=$(dirname "$collection")
	for file in "$collection" "$from/userland.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/userland.img" \
		--trustcache "$from/trustcache.img" \
		--smp "$cpus" \
		"${machine[@]}" \
		--out "$out" \
		--boot-args "$boot_args stress" \
		--timeout 600 \
		--until 'initproc failed to start'
	log=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^stress' "$log" || true
	# init is process 1, so xnu panics when it ends. Any other panic is a failure.
	if grep -aE 'panic\(cpu' "$log" | grep -avF 'initproc failed to start' >&2; then
		fail "$arch, $cpus processors: xnu panicked"
	fi
	# hw.activecpu says that every processor runs. The kernel's "Started cpu" lines do not
	# do for that: kprintf writes them past the console buffer that printf uses, so the
	# output of another processor can land inside one. They are shown when a boot fails.
	for want in "$found" \
		'^BSD root: md0,' \
		"^stress: hw\\.ncpu=$cpus hw\\.activecpu=$cpus\$" \
		'^stress: [0-9]+ checks, 0 failed$' \
		'^init: 0 of 1 programs failed$' \
		'initproc failed to start .*\(signal 0, exit status 42 \)$'; do
		line=$(grep -anE "$want" "$log" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			grep -anEi 'cpu|processor' "$log" | tail -n 60 >&2 || true
			fail "$arch, $cpus processors: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	line=$(grep -aE '^stress: speed-up [0-9]+%' "$log" || true)
	[[ $line =~ speed-up\ ([0-9]+)% ]] || fail "$arch, $cpus processors: no speed-up line"
	# Programs run on more than one processor, not only the kernel.
	if [[ $cpus == 4 && $(nproc) -ge 4 && ${BASH_REMATCH[1]} -lt 125 ]]; then
		fail "$arch: 4 processors do the work of ${BASH_REMATCH[1]}% of one"
	fi
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	for cpus in 1 2 4 8; do
		stress "$arch" "$cpus" "$cpus"
	done
	for ((repeat = 1; repeat <= REPEATS; repeat++)); do
		stress "$arch" 4 "4-again-$repeat"
	done
done
BOOT_BUILD_DIR=$BUILD BOOT_CPUS=4 bash "$ROOT/Tests/boot/smoke-userland.sh" "$@"
echo "smoke-xnu-smp: 1, 2, 4 and 8 processors, and 4 of them $REPEATS more times ($*)"
