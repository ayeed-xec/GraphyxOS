#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The comm page is written before its address is published
# (Manifests/xnu/patches/x86-commpage-written-before-published). This test
# builds an x86_64 kernel of its own with Tests/boot/commpage-wait.patch: a wait
# of twenty scheduling quanta between the publication and the first write, so
# the timer interrupt writes the approximate time first, on every start. The
# kernel must print the wait's line twice (the 32-bit and the 64-bit page) and
# then start T0 as every other boot does.
#
# It needs what Kernel/make.sh needs (FORGE, the toolchain on PATH), the
# collection tool (KERNELCACHE), and the kexts, T0 ramdisk and trust cache of
# the gates' x86_64 boot directory (XNU_BOOT, default build/xnu-boot), with the
# family kexts they link against (XNU_FAMILIES).
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-commpage.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

XNU_BOOT=${XNU_BOOT:-$ROOT/build/xnu-boot}
for f in launchd trustcache.img; do
	[[ -f "$XNU_BOOT/$f" ]] || {
		echo "smoke-xnu-commpage: no $f in $XNU_BOOT (set XNU_BOOT)" >&2
		exit 1
	}
done
[[ -d "${XNU_FAMILIES:-}" ]] || {
	echo "smoke-xnu-commpage: XNU_FAMILIES does not name the folder of the family kexts" >&2
	exit 1
}
[[ -x "${KERNELCACHE:-}" ]] || {
	echo "smoke-xnu-commpage: KERNELCACHE does not name the collection tool" >&2
	exit 1
}
[[ -x "${FORGE:-}" ]] || {
	echo "smoke-xnu-commpage: FORGE does not name forge" >&2
	exit 1
}

WAIT='commpage: test wait before the first write'
RUN=$BUILD/kernel
KERNEL_TEST_PATCH=$ROOT/Tests/boot/commpage-wait.patch FORGE=$FORGE "$ROOT/Kernel/make.sh" x86_64 "$RUN" >"$BUILD/make.log" 2>&1 || {
	echo "smoke-xnu-commpage: the kernel did not build; see $BUILD/make.log" >&2
	exit 1
}
unstripped=""
while read -r key value; do
	if [[ $key == kernel ]]; then unstripped=$value; fi
done <"$RUN/x86_64-graphyx/link-facts.txt"
kernel=$(dirname "$unstripped")/$(basename "$unstripped" .unstripped)
[[ -f "$kernel" ]] || kernel=$unstripped
pseudo=$(find "$RUN/x86_64-graphyx/xnu/obj" -type d -path '*/config/System.kext/PlugIns' | head -n 1)
"$KERNELCACHE" -o "$BUILD/boot.kc" --kernel "$kernel" --pseudo "$pseudo" "$XNU_BOOT"/*.kext "$XNU_FAMILIES"/*.kext

OUT=$BUILD/run
"$BOOT/run-xnu.sh" --kernel "$BUILD/boot.kc" --ramdisk "$XNU_BOOT/launchd" --trustcache "$XNU_BOOT/trustcache.img" \
	--out "$OUT" --timeout 240 --until 'exit status 42' || {
	echo "smoke-xnu-commpage: the kernel with the wait did not start T0; see $OUT/serial.log" >&2
	exit 1
}
waits=$(tr -d '\000\r' <"$OUT/serial.log" | grep -ac "$WAIT" || true)
[[ $waits -eq 2 ]] || {
	echo "smoke-xnu-commpage: the wait's line is in the log $waits times, not 2: this kernel is not the test kernel" >&2
	exit 1
}
echo "smoke-xnu-commpage: the timer wrote the comm page first on both pages, and xnu went on to run T0"
