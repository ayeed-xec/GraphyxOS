#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The verified boot chain on x86_64 (Docs/design/BOOT-TRUST.md): a good chain
# boots; a manifest, kernel, trust cache or RAM disk that is not what was
# signed is refused with its own message, and so is a missing manifest; text
# on the volume does not reach a kernel whose manifest did not allow it.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-trust.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}

for tool in qemu-system-x86_64 clang; do
	command -v "$tool" >/dev/null 2>&1 || {
		echo "smoke-trust: $tool not installed" >&2
		exit 1
	}
done

paths=$(bash "$BOOT/build.sh")
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"
LOADER="$KDIR/BOOTX64.EFI"
KERNEL="$KDIR/testkernel.elf"
MACHO="$KDIR/testkernel-macho"
MKMANIFEST="$KDIR/mkmanifest"

# Stand-ins for the two other objects: the loader proves their bytes and the
# ELF test kernel does not read them.
head -c 5000 "$KERNEL" >"$BUILD/trust.bin"
cat "$KERNEL" "$KERNEL" "$KERNEL" "$KERNEL" "$KERNEL" "$KERNEL" >"$BUILD/ramdisk.whole"
head -c 70000 "$BUILD/ramdisk.whole" >"$BUILD/ramdisk.bin"
[[ $(stat -c %s "$BUILD/ramdisk.bin") == 70000 ]]
printf 'boot-args=from-the-volume debug=0x800\n' >"$BUILD/boot.cfg"

# flip <in> <out> <offset>: a copy with one bit of one byte changed.
flip()
{
	cp "$1" "$2"
	local byte
	byte=$(od -An -tu1 -j "$3" -N1 "$1")
	printf '%b' "\\0$(printf '%03o' $((byte ^ 1)))" | dd of="$2" bs=1 seek="$3" conv=notrunc status=none
}

sign()
{
	local out=$1
	shift
	"$MKMANIFEST" sign --arch x86_64 --key-id 2 --seed "$KDIR/boot-key.seed" --kernel "$KERNEL" \
		--out "$out" "$@"
}

FAILED=0
# boot <name> <image options...>: builds an image and runs it until the test
# kernel has ended its report, or to the time limit.
STOP='PANIC END'
boot()
{
	local name=$1
	shift
	bash "$BOOT/image.sh" --loader "$LOADER" --ovmf-dir "$OVMF_DIR" \
		--output "$BUILD/$name.img" "$@" >/dev/null
	bash "$BOOT/run.sh" --image "$BUILD/$name.img" --log "$BUILD/$name.log" \
		--ovmf-dir "$OVMF_DIR" --timeout "${TRUST_TIMEOUT:-25}" --no-probe --until "$STOP" \
		"${RUN_OPTIONS[@]}" >/dev/null
}
RUN_OPTIONS=()

# boot_refused <name> <image options...>: the same, for an image the loader
# should refuse: the machine is stopped at the loader's refusal.
boot_refused()
{
	STOP='LOADER ERR' boot "$@"
}

# expect <name> <line>: the serial log holds the line.
expect()
{
	if grep -aFq -- "$2" "$BUILD/$1.log"; then
		echo "smoke-trust: $1: $2"
	else
		echo "smoke-trust: FAIL $1: missing: $2" >&2
		FAILED=1
	fi
}

# refuse <name> <line>: the line is there and no kernel was started.
refuse()
{
	expect "$1" "$2"
	if grep -aq -e 'LOADER parsed' -e 'TESTKERNEL' -e 'PANIC BEGIN' "$BUILD/$1.log"; then
		echo "smoke-trust: FAIL $1: the loader went on after a refusal" >&2
		FAILED=1
	fi
}

full=(--test-kernel "$KERNEL" --trustcache "$BUILD/trust.bin" --ramdisk "$BUILD/ramdisk.bin")

# 1. A good chain boots: the Mach-O test kernel, entered as xnu is, with a
# RAM disk and a trust cache beside it, and the ELF test kernel alone.
RUN_OPTIONS=(--entry xnu)
boot good --test-kernel "$MACHO" --trustcache "$BUILD/trust.bin" --ramdisk "$BUILD/ramdisk.bin" \
	--command-line "bootline signed-line" --policy 0x9
# That kernel cannot be moved, so it starts only at a fixed address, which is
# policy bit 3 (BOOT-TRUST.md section 10). Without the bit it is not started.
boot_refused fixed-kernel --test-kernel "$MACHO" --command-line "bootline signed-line" --policy 0x1
RUN_OPTIONS=()
expect fixed-kernel 'LOADER ERR slide fixed-kernel'
if grep -aq -e 'TESTKERNEL' -e 'PANIC BEGIN' -e 'LOADER ebs-ok' "$BUILD/fixed-kernel.log"; then
	echo "smoke-trust: FAIL fixed-kernel: a kernel that cannot be moved was started without the policy for it" >&2
	FAILED=1
fi
expect good 'LOADER slide fixed'
expect good 'LOADER trust ok kernel'
expect good 'LOADER trust ok trust-cache'
expect good 'LOADER trust ok ramdisk'
expect good 'LOADER trust epoch store=absent floor=0x0000000000000000'
expect good 'key-id=0x0000000000000002 developer=0x0000000000000001 test-keys=0x0000000000000001'
expect good 'LOADER developer-mode'
expect good 'LOADER cmdline bootline signed-line'
expect good 'TESTKERNEL ramdisk-ok'
expect good 'PSTR probe-reached'
boot good-elf --test-kernel "$KERNEL" --command-line "bootline signed-line" --policy 0x1
expect good-elf 'LOADER trust ok kernel'
expect good-elf 'PSTR probe-reached'

# 2. No manifest.
boot_refused missing "${full[@]}" --no-manifest
refuse missing 'LOADER ERR trust manifest missing'

# The manifest the next cases alter: 64 header + 3 * 64 objects + line + 64.
sign "$BUILD/base.manifest" --policy 0x1 --command-line "bootline signed-line" \
	--trust-cache "$BUILD/trust.bin" --ramdisk "$BUILD/ramdisk.bin"
size=$(stat -c %s "$BUILD/base.manifest")

# 3. One bit of the manifest changed: the signature, the policy, a digest.
n=0
for offset in $((size - 1)) 32 $((64 + 16)) $((64 + 64 + 20)) $((64 + 128 + 63)) 24; do
	n=$((n + 1))
	flip "$BUILD/base.manifest" "$BUILD/flipped-$n.manifest" "$offset"
	boot_refused "flipped-$n" "${full[@]}" --manifest "$BUILD/flipped-$n.manifest"
	refuse "flipped-$n" 'LOADER ERR trust manifest signature'
done

# 4. Signed by a key this loader was not built with.
"$MKMANIFEST" keygen --seed "$BUILD/other.seed" --public "$BUILD/other.pub"
"$MKMANIFEST" sign --arch x86_64 --key-id 2 --seed "$BUILD/other.seed" --kernel "$KERNEL" \
	--policy 0x1 --out "$BUILD/other-key.manifest"
boot_refused other-key --test-kernel "$KERNEL" --manifest "$BUILD/other-key.manifest"
refuse other-key 'LOADER ERR trust manifest signature'

# 5. A key id the loader has no key for, and another machine type.
"$MKMANIFEST" sign --arch x86_64 --key-id 1 --seed "$KDIR/boot-key.seed" --kernel "$KERNEL" \
	--out "$BUILD/key-1.manifest"
boot_refused key-1 --test-kernel "$KERNEL" --manifest "$BUILD/key-1.manifest"
refuse key-1 'LOADER ERR trust manifest key'
"$MKMANIFEST" sign --arch arm64 --key-id 2 --seed "$KDIR/boot-key.seed" --kernel "$KERNEL" \
	--out "$BUILD/arm64.manifest"
boot_refused other-arch --test-kernel "$KERNEL" --manifest "$BUILD/arm64.manifest"
refuse other-arch 'LOADER ERR trust manifest architecture'

# 6. Each object changed after signing: one bit, then the size.
flip "$KERNEL" "$BUILD/kernel.flipped" 4096
boot_refused kernel-bit --test-kernel "$BUILD/kernel.flipped" --trustcache "$BUILD/trust.bin" \
	--ramdisk "$BUILD/ramdisk.bin" --manifest "$BUILD/base.manifest"
refuse kernel-bit 'LOADER ERR trust kernel digest'
{
	cat "$KERNEL"
	printf 'x'
} >"$BUILD/kernel.longer"
boot_refused kernel-size --test-kernel "$BUILD/kernel.longer" --trustcache "$BUILD/trust.bin" \
	--ramdisk "$BUILD/ramdisk.bin" --manifest "$BUILD/base.manifest"
refuse kernel-size 'LOADER ERR trust kernel size'

flip "$BUILD/trust.bin" "$BUILD/trust.flipped" 4999
boot_refused trust-bit --test-kernel "$KERNEL" --trustcache "$BUILD/trust.flipped" \
	--ramdisk "$BUILD/ramdisk.bin" --manifest "$BUILD/base.manifest"
refuse trust-bit 'LOADER ERR trust trust-cache digest'
boot_refused trust-missing --test-kernel "$KERNEL" --ramdisk "$BUILD/ramdisk.bin" \
	--manifest "$BUILD/base.manifest"
refuse trust-missing 'LOADER ERR trust trust-cache missing'

flip "$BUILD/ramdisk.bin" "$BUILD/ramdisk.flipped" 69999
bash "$BOOT/image.sh" --loader "$LOADER" --ovmf-dir "$OVMF_DIR" --output "$BUILD/ramdisk-bit.img" \
	--test-kernel "$KERNEL" --trustcache "$BUILD/trust.bin" --ramdisk "$BUILD/ramdisk.flipped" \
	--manifest "$BUILD/base.manifest" >/dev/null
bash "$BOOT/run.sh" --image "$BUILD/ramdisk-bit.img" --log "$BUILD/ramdisk-bit.log" \
	--ovmf-dir "$OVMF_DIR" --timeout "${TRUST_TIMEOUT:-25}" --no-probe --until 'LOADER ERR' >/dev/null
expect ramdisk-bit 'LOADER ERR trust ramdisk digest'
if grep -aq -e 'TESTKERNEL' -e 'PANIC BEGIN' "$BUILD/ramdisk-bit.log"; then
	echo "smoke-trust: FAIL ramdisk-bit: a kernel started" >&2
	FAILED=1
fi
head -c 69999 "$BUILD/ramdisk.bin" >"$BUILD/ramdisk.shorter"
boot_refused ramdisk-size --test-kernel "$KERNEL" --trustcache "$BUILD/trust.bin" \
	--ramdisk "$BUILD/ramdisk.shorter" --manifest "$BUILD/base.manifest"
refuse ramdisk-size 'LOADER ERR trust ramdisk size'

# 7. A file the manifest does not name is not used.
sign "$BUILD/kernel-only.manifest" --policy 0x1 --command-line "bootline signed-line"
boot unnamed "${full[@]}" --manifest "$BUILD/kernel-only.manifest" --command-line ignored
expect unnamed 'PSTR probe-reached'
if grep -aq -e 'LOADER ramdisk' -e 'LOADER trust cache' "$BUILD/unnamed.log"; then
	echo "smoke-trust: FAIL unnamed: a file the manifest does not name was opened" >&2
	FAILED=1
fi

# 8. Without the operator-arguments bit, \boot.cfg says nothing.
boot strict --test-kernel "$KERNEL" --config "$BUILD/boot.cfg" --policy 0 --command-line "-v"
expect strict 'LOADER cmdline -v'
expect strict 'PSTR probe-reached'
if grep -aq 'from-the-volume' "$BUILD/strict.log"; then
	echo "smoke-trust: FAIL strict: text from the volume reached the command line" >&2
	FAILED=1
fi
# With it the text is added, but a debugger word still needs its own bit.
boot operator --test-kernel "$KERNEL" --config "$BUILD/boot.cfg" --policy 0x7 \
	--command-line "bootline signed-line"
expect operator 'LOADER cmdline bootline signed-line from-the-volume debug=0x800'
boot_refused operator-debug --test-kernel "$KERNEL" --config "$BUILD/boot.cfg" --policy 0x3
refuse operator-debug 'LOADER ERR trust command-line not-allowed'

# 9. The epoch. A second loader holds a test key in the production slot; the
# machine's variable store is kept from boot to boot.
paths=$(BOOT_TEST_PRODUCTION_KEY=1 bash "$BOOT/build.sh")
PDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		PDIR=${line#build=}
		break
	fi
done <<<"$paths"
LOADER="$PDIR/BOOTX64.EFI"
KERNEL="$PDIR/testkernel.elf"
RUN_OPTIONS=(--vars "$BUILD/epoch-vars.fd")
production=(--test-kernel "$KERNEL" --key-id 1 --seed "$PDIR/boot-test-production.seed"
	--policy 0 --command-line "-v")

# The production chain stores its epoch before the kernel runs.
boot epoch-first "${production[@]}" --epoch 3
expect epoch-first 'LOADER trust epoch store=absent floor=0x0000000000000000'
expect epoch-first 'LOADER trust epoch stored=0x0000000000000003'
expect epoch-first 'epoch=0x0000000000000003 policy=0x0000000000000000 key-id=0x0000000000000001 developer=0x0000000000000000 test-keys=0x0000000000000001'
# An older one is refused from then on; the same one is not, and stores nothing.
boot_refused epoch-older "${production[@]}" --epoch 2
refuse epoch-older 'LOADER ERR trust epoch old'
boot epoch-same "${production[@]}" --epoch 3
expect epoch-same 'LOADER trust epoch store=value floor=0x0000000000000003'
expect epoch-same 'PSTR probe-reached'
if grep -aq 'LOADER trust epoch stored' "$BUILD/epoch-same.log"; then
	echo "smoke-trust: FAIL epoch-same: an equal epoch was stored again" >&2
	FAILED=1
fi
# The per-build key answers to the stored epoch and never raises it.
boot epoch-build-high --test-kernel "$KERNEL" --epoch 9 --policy 0x1
expect epoch-build-high 'PSTR probe-reached'
if grep -aq 'LOADER trust epoch stored' "$BUILD/epoch-build-high.log"; then
	echo "smoke-trust: FAIL epoch-build-high: the per-build key stored an epoch" >&2
	FAILED=1
fi
boot epoch-after "${production[@]}" --epoch 3
expect epoch-after 'LOADER trust epoch store=value floor=0x0000000000000003'
expect epoch-after 'PSTR probe-reached'
boot_refused epoch-build-low --test-kernel "$KERNEL" --epoch 2 --policy 0x1
refuse epoch-build-low 'LOADER ERR trust epoch old'
# A higher production epoch moves the floor.
boot epoch-raise "${production[@]}" --epoch 4
expect epoch-raise 'LOADER trust epoch stored=0x0000000000000004'
boot_refused epoch-back "${production[@]}" --epoch 3
refuse epoch-back 'LOADER ERR trust epoch old'
RUN_OPTIONS=()

if [[ "$FAILED" != 0 ]]; then
	echo "smoke-trust: FAILED" >&2
	exit 1
fi
echo "smoke-trust: the boot chain holds"
