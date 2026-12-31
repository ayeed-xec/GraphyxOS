#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# arm64 xnu on machines that are not in order (ADR-579). The loader has to leave out
# each processor that does not start, and xnu to run on the rest:
#
#   cluster  the tree names 0x101 0x100 0x102 0x2 0x200 0x1 0x0, in that order, and
#            0x0 runs first. PSCI refuses 0x102, which the machine lacks, 0x2 never
#            answers, because QEMU's debugger holds it, and the board has no place for
#            0x200. Four are left, and no MPIDR among them is a logical number.
#   limit    the same tree with cpus=2: xnu takes one, and the one it runs on.
#
# Both boot /bin/stress. XNU_ARM64_KERNELCACHE names the kernel collection;
# userland.img and trustcache.img are beside it.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR/cpus
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-arm64-cpus.XXXXXX")
fi

fail() {
	echo "smoke-xnu-arm64-cpus: $*" >&2
	exit 1
}

collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
from=$(dirname "$collection")
for file in "$collection" "$from/userland.img" "$from/trustcache.img"; do
	[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
done
for tool in fdt-cpus gdb-hold; do
	clang -std=gnu17 -O2 -Wall -Wextra -Wconversion -Werror -fuse-ld=lld \
		-o "$BUILD/$tool" "$ROOT/Tests/boot/$tool.c"
done

# 18 processors are two of the clusters of 16 that QEMU makes: 0x0 to 0xf, 0x100
# and 0x101. Those the tree does not name stay off.
SMP=18
qemu-system-aarch64 \
	-machine "virt,gic-version=3,virtualization=off,secure=off,acpi=off,dumpdtb=$BUILD/machine.dtb" \
	-cpu cortex-a710 -smp "$SMP" -m 2G -display none >"$BUILD/dumpdtb.log" 2>&1 || true
[[ -s "$BUILD/machine.dtb" ]] || fail "QEMU dumped no device tree: $(cat "$BUILD/dumpdtb.log")"
"$BUILD/fdt-cpus" "$BUILD/machine.dtb" "$BUILD/cluster.dtb" 0x101 0x100 0x102 0x2 0x200 0x1 0x0

# boot NAME BOOT-ARGS PATTERN...: the serial log has to hold each pattern, in order.
boot() {
	local name=$1 args=$2 out=$BUILD/$1 log want line prev=0 hold status=0
	shift 2
	# The machine waits for the debugger, which lets all go but the third
	# processor, 0x2. A Unix socket's path has to be short.
	local socket
	socket=$(mktemp -d)/port
	(
		until [[ -S "$socket" ]]; do sleep 0.2; done
		exec "$BUILD/gdb-hold" "$socket" 3
	) &
	hold=$!
	QEMU_ARGS="-S -gdb unix:$socket,server=on,wait=off" bash "$ROOT/Boot/run-xnu-arm64.sh" \
		--kernel "$collection" \
		--ramdisk "$from/userland.img" \
		--trustcache "$from/trustcache.img" \
		--cpu cortex-a710 \
		--smp "$SMP" \
		--dtb "$BUILD/cluster.dtb" \
		--out "$out" \
		--boot-args "debug=0x4e serial=3 -v keepsyms=1 -noprogress ml-timeout-global-scale=20 stress $args" \
		--timeout 600 \
		--until 'initproc failed to start' || status=$?
	kill "$hold" 2>/dev/null || true
	wait "$hold" 2>/dev/null || true
	[[ $status = 0 ]] || fail "$name: the machine did not get to the end"
	log=$out/serial.txt
	tr -d '\000\r' <"$out/serial.log" >"$log"
	grep -aE '^(LOADER cpu|stress)' "$log" || true
	if grep -aE 'panic\(cpu' "$log" | grep -avF 'initproc failed to start' >&2; then
		fail "$name: xnu panicked"
	fi
	for want in \
		'^LOADER cpu 0x0000000000000101 ok$' \
		'^LOADER cpu 0x0000000000000100 ok$' \
		'^LOADER cpu 0x0000000000000102 left out: refused, PSCI 0xfffffffe$' \
		'^LOADER cpu 0x0000000000000002 left out: silent$' \
		'^LOADER cpu 0x0000000000000200 left out: the board has no place for its affinity$' \
		'^LOADER cpu 0x0000000000000001 ok$' \
		'^LOADER cpu 0x0000000000000000 boot$' \
		'VIRTBOARD board, 4 CPU node\(s\)' \
		"$@" \
		'^stress: [0-9]+ checks, 0 failed$' \
		'^init: 0 of 1 programs failed$' \
		'initproc failed to start .*\(signal 0, exit status 42 \)$'; do
		line=$(grep -anE "$want" "$log" | head -n 1 | cut -d: -f1 || true)
		[[ -n "$line" && "$line" -gt "$prev" ]] ||
			fail "$name: the serial log lacks (or has out of order): $want"
		prev=$line
	done
}

boot cluster '' '^stress: hw\.ncpu=4 hw\.activecpu=4$'
boot limit 'cpus=2' '^stress: hw\.ncpu=2 hw\.activecpu=2$'
echo "smoke-xnu-arm64-cpus: refused, silent and unplaceable processors were left out"
