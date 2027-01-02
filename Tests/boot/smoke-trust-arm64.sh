#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The verified boot chain on arm64 (Docs/design/BOOT-TRUST.md). The rules are
# one unit for every architecture and Tests/boot/smoke-trust.sh goes through
# them on x86_64; this test shows that the arm64 loader holds to them too: a
# good chain boots, and a changed manifest, kernel, trust cache or RAM disk is
# refused with its own line and no kernel is started.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-trust-arm64.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
AAVMF_DIR=${AAVMF_DIR:-/usr/share/qemu-efi-aarch64}
AAVMF_CODE=${AAVMF_CODE:-$AAVMF_DIR/QEMU_EFI.fd}

for tool in qemu-system-aarch64 clang; do
	command -v "$tool" >/dev/null 2>&1 || {
		echo "smoke-trust-arm64: $tool not installed" >&2
		exit 1
	}
done
[[ -f "$AAVMF_CODE" ]] || {
	echo "smoke-trust-arm64: AAVMF firmware not found at $AAVMF_CODE" >&2
	exit 1
}

paths=$(bash "$BOOT/build.sh")
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"
LOADER="$KDIR/BOOTAA64.EFI"
KERNEL="$KDIR/testkernel-a64.elf"

head -c 5000 "$KERNEL" >"$BUILD/trust.bin"
head -c 40000 "$KERNEL" >"$BUILD/ramdisk.bin"

# flip <in> <out> <offset>: a copy with one bit of one byte changed.
flip()
{
	cp "$1" "$2"
	local byte
	byte=$(od -An -tu1 -j "$3" -N1 "$1")
	printf '%b' "\\0$(printf '%03o' $((byte ^ 1)))" | dd of="$2" bs=1 seek="$3" conv=notrunc status=none
}

# On arm64 a trust cache is handed over on the VIRTBOARD board only (ADR-173),
# and the ELF test kernel is not that board: the chain that boots has a kernel
# and a RAM disk, and a second manifest names a trust cache to show that a
# changed one is refused where it is proved, before any of that matters.
sign()
{
	local out=$1
	shift
	"$KDIR/mkmanifest" sign --arch arm64 --key-id 2 --seed "$KDIR/boot-key.seed" \
		--kernel "$KERNEL" --ramdisk "$BUILD/ramdisk.bin" --policy 0x1 \
		--command-line "bootline signed-line" --out "$out" "$@"
}
sign "$BUILD/good.manifest"
sign "$BUILD/with-trust.manifest" --trust-cache "$BUILD/trust.bin"
flip "$BUILD/good.manifest" "$BUILD/flipped.manifest" 24
flip "$KERNEL" "$BUILD/kernel.flipped" 4097
flip "$BUILD/trust.bin" "$BUILD/trust.flipped" 100
flip "$BUILD/ramdisk.bin" "$BUILD/ramdisk.flipped" 39999

FAILED=0
# boot <name> <manifest> <kernel> <ram disk> [<trust cache>]
boot()
{
	local trust=()
	[[ $# -lt 5 ]] || trust=(--trustcache "$5")
	bash "$BOOT/image.sh" --loader "$LOADER" --aavmf-dir "$AAVMF_DIR" --boot-name BOOTAA64.EFI \
		--output "$BUILD/$1.img" --manifest "$2" --test-kernel "$3" --ramdisk "$4" \
		"${trust[@]}" >/dev/null
	# The run script judges a whole boot; here the log is judged below.
	bash "$BOOT/run-arm64.sh" --image "$BUILD/$1.img" --log "$BUILD/$1.log" \
		--aavmf "$AAVMF_CODE" --timeout "${TRUST_TIMEOUT:-40}" >/dev/null 2>&1 || true
}

expect()
{
	if grep -aFq -- "$2" "$BUILD/$1.log"; then
		echo "smoke-trust-arm64: $1: $2"
	else
		echo "smoke-trust-arm64: FAIL $1: missing: $2" >&2
		FAILED=1
	fi
}

refuse()
{
	expect "$1" "$2"
	if grep -aq -e 'LOADER parsed' -e 'TESTKERNEL' -e 'PANIC BEGIN' "$BUILD/$1.log"; then
		echo "smoke-trust-arm64: FAIL $1: the loader went on after a refusal" >&2
		FAILED=1
	fi
}

boot good "$BUILD/good.manifest" "$KERNEL" "$BUILD/ramdisk.bin"
expect good 'LOADER trust ok kernel'
expect good 'LOADER trust ok ramdisk'
expect good 'LOADER cmdline bootline signed-line'
expect good 'key-id=0x0000000000000002 developer=0x0000000000000001 test-keys=0x0000000000000001'
expect good 'PSTR probe-reached'

boot manifest-bit "$BUILD/flipped.manifest" "$KERNEL" "$BUILD/ramdisk.bin"
refuse manifest-bit 'LOADER ERR trust manifest signature'
boot kernel-bit "$BUILD/good.manifest" "$BUILD/kernel.flipped" "$BUILD/ramdisk.bin"
refuse kernel-bit 'LOADER ERR trust kernel digest'
boot trust-bit "$BUILD/with-trust.manifest" "$KERNEL" "$BUILD/ramdisk.bin" "$BUILD/trust.flipped"
refuse trust-bit 'LOADER ERR trust trust-cache digest'
boot ramdisk-bit "$BUILD/good.manifest" "$KERNEL" "$BUILD/ramdisk.flipped"
expect ramdisk-bit 'LOADER ERR trust ramdisk digest'
if grep -aq -e 'TESTKERNEL' -e 'PANIC BEGIN' "$BUILD/ramdisk-bit.log"; then
	echo "smoke-trust-arm64: FAIL ramdisk-bit: a kernel ran" >&2
	FAILED=1
fi

if [[ "$FAILED" != 0 ]]; then
	echo "smoke-trust-arm64: FAILED" >&2
	exit 1
fi
echo "smoke-trust-arm64: the boot chain holds"
