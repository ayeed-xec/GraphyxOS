#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# No device is published before the boot processor takes interrupts
# (ACPIPlatformExpert::configure). This test builds an x86_64 kernel of its own
# with Tests/boot/cpu-wait.patch: every processor driver starts three seconds
# late. Tests/boot/smoke-disk.sh then has to pass with that kernel and an NVMe
# disk, and the kernel must print the wait's line (at least once: several
# processors can print at the same time and mix their lines).
#
# It needs what Kernel/make.sh needs (FORGE, the toolchain on PATH), the
# collection tool (KERNELCACHE), the kexts, disk root and trust cache of the
# gates' x86_64 boot directory (XNU_BOOT, default build/xnu-boot) and the
# family kexts they link against (XNU_FAMILIES). BOOT_CPUS is 4 without a value.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-cpu-first.XXXXXX")
fi

fail() {
	echo "smoke-xnu-cpu-first: $*" >&2
	exit 1
}

XNU_BOOT=${XNU_BOOT:-$ROOT/build/xnu-boot}
for f in disk.img trustcache.img; do
	[[ -f "$XNU_BOOT/$f" ]] || fail "no $f in $XNU_BOOT (set XNU_BOOT)"
done
[[ -d "${XNU_FAMILIES:-}" ]] || fail "XNU_FAMILIES does not name the folder of the family kexts"
[[ -x "${KERNELCACHE:-}" ]] || fail "KERNELCACHE does not name the collection tool"
[[ -x "${FORGE:-}" ]] || fail "FORGE does not name forge"
CPUS=${BOOT_CPUS:-4}

WAIT='IOCPU: test wait before the processor driver starts'
RUN=$BUILD/kernel
KERNEL_TEST_PATCH=$ROOT/Tests/boot/cpu-wait.patch FORGE=$FORGE "$ROOT/Kernel/make.sh" x86_64 "$RUN" >"$BUILD/make.log" 2>&1 ||
	fail "the kernel did not build; see $BUILD/make.log"
unstripped=""
while read -r key value; do
	if [[ $key == kernel ]]; then unstripped=$value; fi
done <"$RUN/x86_64-graphyx/link-facts.txt"
kernel=$(dirname "$unstripped")/$(basename "$unstripped" .unstripped)
[[ -f "$kernel" ]] || kernel=$unstripped
pseudo=$(find "$RUN/x86_64-graphyx/xnu/obj" -type d -path '*/config/System.kext/PlugIns' | head -n 1)
mkdir -p "$BUILD/collection"
"$KERNELCACHE" -o "$BUILD/collection/boot.kc" --kernel "$kernel" --pseudo "$pseudo" \
	"$XNU_BOOT"/*.kext "$XNU_FAMILIES"/*.kext
cp "$XNU_BOOT/disk.img" "$XNU_BOOT/trustcache.img" "$BUILD/collection/"

BOOT_BUILD_DIR=$BUILD/disk BOOT_CPUS=$CPUS XNU_KERNELCACHE=$BUILD/collection/boot.kc \
	bash "$ROOT/Tests/boot/smoke-disk.sh" x86_64 ||
	fail "the disk test did not pass with the late processor drivers; see $BUILD/disk"
for start in first second; do
	log=$BUILD/disk/disk-x86_64-$start/serial.txt
	waits=$(grep -ac "$WAIT" "$log" || true)
	[[ $waits -ge 1 ]] ||
		fail "$start start: the wait's line is not in the log: this kernel is not the test kernel"
done
echo "smoke-xnu-cpu-first: with processor drivers three seconds late, the disk came after the boot processor ($CPUS processors)"
