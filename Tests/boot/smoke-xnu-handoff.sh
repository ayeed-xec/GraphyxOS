#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The x86_64 hand-off a real XNU needs, proven with the Mach-O test kernel
# under QEMU and OVMF (Docs/BootArgs.md). Three boots of one image:
#
#  1. ACPI S3 offered, as QEMU does by default. OVMF then keeps memory at
#     8 MB for good, inside the range the kernel and the loader's data need,
#     and the loader must refuse: no kernel line may appear. The memory map
#     the loader prints must be whole and must show the region it names.
#  2. S3 off. The same range now holds boot-services memory the firmware uses
#     until ExitBootServices, so the loader has to stage the kernel and move
#     it in afterwards; the kernel validates everything it was handed and
#     calls the firmware's runtime services through their new addresses.
#  3. The platform Boot/run-xnu.sh sets up for XNU itself: a processor XNU
#     accepts, a random seed mixed from the processor's and the firmware's
#     generators, and the documented default boot arguments.
#  4. The same with the processor model that has no generator of its own, so
#     the seed can only be the firmware's EFI_RNG_PROTOCOL.
#
# Boots 2, 3 and 4 must hand the kernel three different random seeds.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-handoff.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

command -v qemu-system-x86_64 >/dev/null 2>&1 || {
	echo "smoke-xnu-handoff: qemu-system-x86_64 not installed" >&2
	exit 1
}
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
if [[ ! -d "$OVMF_DIR" ]]; then
	echo "smoke-xnu-handoff: $OVMF_DIR missing (ovmf package not installed yet)" >&2
	exit 1
fi

fail() {
	echo "smoke-xnu-handoff: $*" >&2
	exit 1
}

# The value of key= on a line, without the 0x.
field() {
	local rest=${1#*"$2=0x"}
	[[ $rest != "$1" ]] || fail "no $2= in: $1"
	echo "${rest%%[^0-9a-f]*}"
}

paths=$(bash "$BOOT/build.sh")
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"

bash "$BOOT/image.sh" \
	--loader "$KDIR/BOOTX64.EFI" \
	--test-kernel "$KDIR/testkernel-macho" \
	--output "$BUILD/esp-handoff.img" >/dev/null

# ---- 1. S3 offered: the placement is refused --------------------------------
REFUSED="$BUILD/serial-refused.log"
bash "$BOOT/run.sh" --entry xnu --s3 on --no-probe --timeout 45 \
	--image "$BUILD/esp-handoff.img" --log "$REFUSED"

if grep -a -q '^TESTKERNEL\|^PANIC' "$REFUSED"; then
	fail "a kernel ran although the firmware keeps part of its range ($REFUSED)"
fi
refusal=$(grep -a '^LOADER ERR placement blocked' "$REFUSED") ||
	fail "the loader did not refuse the placement ($REFUSED)"
refusal=${refusal//$'\r'/}
start=$(field "$refusal" start)
end=$(field "$refusal" end)
at=$(field "$refusal" at)
type=$(field "$refusal" type)
# ACPI NVS is type 10 (UEFI 2.10, table 7-5).
[[ $type == 0000000a ]] || fail "blocked by type 0x$type, expected ACPI NVS: $refusal"
((16#$start <= 16#$at && 16#$at < 16#$end)) || fail "the blocked page is outside the range: $refusal"

# The dump is whole (every run printed) and one line per run, and the page
# the loader names is in a run of the type it names.
summary=$(grep -a '^LOADER mmap-end' "$REFUSED") || fail "no memory map summary ($REFUSED)"
summary=${summary//$'\r'/}
runs=$(field "$summary" runs)
printed=$(field "$summary" printed)
lines=$(grep -a -c '^LOADER mmap type=' "$REFUSED")
[[ $runs == "$printed" ]] || fail "the memory map dump is truncated: $summary"
((lines == 16#$printed)) || fail "$lines memory map lines for $summary"
covered=0
while IFS= read -r line; do
	line=${line//$'\r'/}
	[[ $line == "LOADER mmap type="* ]] || continue
	run_start=$(field "$line" start)
	run_pages=$(field "$line" pages)
	if ((16#$run_start <= 16#$at && 16#$at < 16#$run_start + 16#$run_pages * 4096)); then
		[[ $(field "$line" type) == "$type" ]] || fail "the map shows another type at 0x$at: $line"
		covered=1
	fi
done <"$REFUSED"
[[ $covered == 1 ]] || fail "the memory map dump has no run that holds 0x$at"
echo "smoke-xnu-handoff: refused with S3 offered ($refusal)"

# ---- 2. S3 off: staged over boot-services memory, hand-off validated --------
STAGED="$BUILD/serial-staged.log"
bash "$BOOT/run.sh" --entry xnu --timeout 60 \
	--image "$BUILD/esp-handoff.img" --log "$STAGED"

placed=$(grep -a '^LOADER placement reclaim' "$STAGED") ||
	fail "the kernel's range held no boot-services memory, so staging was not tested ($STAGED)"
placed=${placed//$'\r'/}
reclaim=$(field "$placed" reclaim-pages)
((16#$reclaim > 0)) || fail "no pages to reclaim: $placed"
start=$(field "$placed" start)
end=$(field "$placed" end)
# Boot-services data (type 4) of the firmware's inside the range, by the map.
inside=0
while IFS= read -r line; do
	line=${line//$'\r'/}
	[[ $line == "LOADER mmap type=0x00000004 "* ]] || continue
	run_start=$(field "$line" start)
	run_pages=$(field "$line" pages)
	if ((16#$run_start < 16#$end && 16#$start < 16#$run_start + 16#$run_pages * 4096)); then
		inside=1
	fi
done <"$STAGED"
[[ $inside == 1 ]] || fail "the map shows no boot-services data inside the kernel's range"
grep -a -q '^LOADER svam-ok ' "$STAGED" || fail "SetVirtualAddressMap was not reported ($STAGED)"
grep -a -q '^DTREE compatible=ACPI,graphyx,vm options=1' "$STAGED" ||
	fail "the root compatible list or /options is missing ($STAGED)"
# R1: XNU's early read of the EFI system table through the static map finds the
# MADT and counts the one enabled processor.
grep -a -q '^CHECK madt-cpus=0x0000000000000001' "$STAGED" ||
	fail "the MADT processor count read the way XNU does is not 1 ($STAGED)"
grep -a -q '^CHECK get-time status=0x0000000000000000 ' "$STAGED" ||
	fail "GetTime was not called through the runtime window ($STAGED)"
# EFI_NOT_FOUND for a variable nobody set: the variable store answered.
grep -a -q '^CHECK get-variable-absent status=0x800000000000000e' "$STAGED" ||
	fail "GetVariable was not called through the runtime window ($STAGED)"
seed_staged=$(grep -a '^DTREE random-seed fold=' "$STAGED") || fail "no random seed line ($STAGED)"
echo "smoke-xnu-handoff: staged boot validated ($placed)"

# ---- 3. the XNU platform of Boot/run-xnu.sh ---------------------------------
# The test kernel cannot be moved, so its manifests fix the address: run-xnu.sh's
# policy with bit 3 (BOOT-TRUST.md section 10).
bash "$BOOT/run-xnu.sh" \
	--kernel "$KDIR/testkernel-macho" \
	--policy 0xd \
	--loader "$KDIR/BOOTX64.EFI" \
	--out "$BUILD/xnu-platform" \
	--timeout 90 \
	--until "PANIC END"
PLATFORM="$BUILD/xnu-platform/serial.log"
bash "$BOOT/expect-probe.sh" "$PLATFORM" smoke-xnu-handoff \
	revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci x86_64-xnu
# Family 6, model 0x5e (Skylake): a processor osfmk/i386/cpuid.c accepts.
grep -a -q '^LOADER cpu vendor=GenuineIntel signature=0x000506e' "$PLATFORM" ||
	fail "the processor is not the Skylake model run-xnu.sh asks for ($PLATFORM)"
# EFI_RNG_PROTOCOL (1), RDSEED (2) and RDRAND (4) all answered.
grep -a -q '^LOADER random-seed sources=0x00000007' "$PLATFORM" ||
	fail "the seed was not mixed from the firmware and the processor ($PLATFORM)"
grep -a -A1 '^TESTKERNEL cmdline' "$PLATFORM" | grep -a -q '^debug=0x4e serial=3 -v keepsyms=1' ||
	fail "the kernel did not receive run-xnu.sh's default boot arguments ($PLATFORM)"
seed_platform=$(grep -a '^DTREE random-seed fold=' "$PLATFORM") || fail "no random seed line ($PLATFORM)"

# ---- 3b. -smp 4: XNU's early MADT read counts all four processors ------------
bash "$BOOT/run-xnu.sh" \
	--kernel "$KDIR/testkernel-macho" \
	--policy 0xd \
	--loader "$KDIR/BOOTX64.EFI" \
	--out "$BUILD/xnu-smp4" \
	--smp 4 \
	--timeout 90 \
	--until "PANIC END"
SMP4="$BUILD/xnu-smp4/serial.log"
bash "$BOOT/expect-probe.sh" "$SMP4" smoke-xnu-handoff \
	revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci x86_64-xnu
grep -a -q '^CHECK madt-cpus=0x0000000000000004' "$SMP4" ||
	fail "the MADT processor count under -smp 4 is not 4 ($SMP4)"

# ---- 4. a processor without a generator: the firmware's is the only source --
bash "$BOOT/run-xnu.sh" \
	--kernel "$KDIR/testkernel-macho" \
	--policy 0xd \
	--loader "$KDIR/BOOTX64.EFI" \
	--out "$BUILD/xnu-penryn" \
	--cpu Penryn \
	--boot-args "debug=0x4e serial=3" \
	--timeout 90 \
	--until "PANIC END"
PENRYN="$BUILD/xnu-penryn/serial.log"
bash "$BOOT/expect-probe.sh" "$PENRYN" smoke-xnu-handoff \
	revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci x86_64-xnu
# Family 6, model 23.
grep -a -q '^LOADER cpu vendor=GenuineIntel signature=0x0001067' "$PENRYN" ||
	fail "the processor is not the Penryn model asked for ($PENRYN)"
grep -a -q '^LOADER random-seed sources=0x00000001' "$PENRYN" ||
	fail "the seed did not come from the firmware's generator alone ($PENRYN)"
grep -a -A1 '^TESTKERNEL cmdline' "$PENRYN" | grep -a -q '^debug=0x4e serial=3'$'\r''\?$' ||
	fail "the kernel did not receive the boot arguments given with --boot-args ($PENRYN)"
seed_penryn=$(grep -a '^DTREE random-seed fold=' "$PENRYN") || fail "no random seed line ($PENRYN)"

seed_staged=${seed_staged//$'\r'/}
seed_platform=${seed_platform//$'\r'/}
seed_penryn=${seed_penryn//$'\r'/}
if [[ $seed_staged == "$seed_platform" || $seed_staged == "$seed_penryn" ||
	$seed_platform == "$seed_penryn" ]]; then
	fail "two boots handed the kernel the same random seed ($seed_staged, $seed_platform, $seed_penryn)"
fi

echo "smoke-xnu-handoff: placement, runtime services and platform validated"
