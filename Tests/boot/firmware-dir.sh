#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The Boot scripts take each firmware folder from the environment (OVMF_DIR,
# AAVMF_DIR, RISCV_EFI_DIR) with the system path as the default, and the folder
# of QEMU's own ROMs (QEMU_DATA_DIR) when it is set. A stub qemu
# records the arguments it is given, so this runs without qemu or firmware.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Each run gets its own directory (AGENTS.md): under BOOT_BUILD_DIR when it is
# set (e.g. .scratch/<what>/<run>), else under the generated build/ tree.
PARENT=${BOOT_BUILD_DIR:-$ROOT/build}
mkdir -p "$PARENT"
WORK=$(mktemp -d "$PARENT/firmware-dir.XXXXXX")

fail() {
	echo "firmware-dir: $*" >&2
	exit 1
}

mkdir -p "$WORK/bin" "$WORK/ovmf" "$WORK/aavmf" "$WORK/pair" "$WORK/riscv" "$WORK/files"
for tool in qemu-system-x86_64 qemu-system-aarch64 qemu-system-riscv64; do
	cat > "$WORK/bin/$tool" <<'EOF'
#!/bin/sh
if [ "$1" = --version ]; then
	echo "QEMU emulator version ${QEMU_VERSION:-8.2.10} (Debian 1:8.2.10+ds)"
	exit 0
fi
printf '%s\n' "$@" >> "$QEMU_LOG"
exit 0
EOF
	chmod +x "$WORK/bin/$tool"
done
export PATH="$WORK/bin:$PATH"
export QEMU_LOG="$WORK/qemu-args.log"
printf 'OVMF code\n' > "$WORK/ovmf/OVMF_CODE.fd"
printf 'OVMF vars\n' > "$WORK/ovmf/OVMF_VARS.fd"
printf 'AAVMF code\n' > "$WORK/aavmf/QEMU_EFI.fd"
# The arm64 firmware comes in two folders, as it is installed: QEMU_EFI.fd alone,
# and a code and variable-store pair without it.
printf 'AAVMF code\n' > "$WORK/pair/AAVMF_CODE.fd"
printf 'AAVMF vars\n' > "$WORK/pair/AAVMF_VARS.fd"
printf 'RISCV code\n' > "$WORK/riscv/RISCV_VIRT_CODE.fd"
printf 'RISCV vars\n' > "$WORK/riscv/RISCV_VIRT_VARS.fd"
printf 'firmware\n' > "$WORK/files/opensbi.bin"
printf 'loader\n' > "$WORK/files/BOOTX64.EFI"
printf 'loader64\n' > "$WORK/files/BOOTAA64.EFI"
printf 'kernel\n' > "$WORK/files/kernel"
# Every image carries a signed boot manifest (Docs/design/BOOT-TRUST.md), so
# the stand-in loaders get what a build puts beside a real one: the signing
# tool and a key of their own.
BUILD_DIR="$WORK/files" bash "$ROOT/Boot/mkmanifest/build.sh" > /dev/null
"$WORK/files/mkmanifest" keygen --seed "$WORK/files/boot-key.seed" --public "$WORK/files/boot-key.pub"
: > "$QEMU_LOG"

# run.sh: OVMF_DIR names the folder the firmware is read from.
mkdir -p "$WORK/r1"
printf 'image\n' > "$WORK/r1/esp.img"
: > "$QEMU_LOG"
out=$(OVMF_DIR="$WORK/ovmf" BOOT_BUILD_DIR="$WORK/r1" \
	bash "$ROOT/Boot/run.sh" --no-probe 2>&1) ||
	fail "run.sh failed: $out"
grep -q -F "file=$WORK/ovmf/OVMF_CODE.fd" "$QEMU_LOG" ||
	fail "run.sh did not use OVMF_DIR: $out"
[[ "$out" == *"run.sh: qemu status"* ]] ||
	fail "run.sh did not report the qemu status: $out"
grep -q -x -e '-L' "$QEMU_LOG" &&
	fail "run.sh names a data folder for QEMU that nobody set"

# run.sh: QEMU_DATA_DIR names the folder QEMU reads its ROMs from, for a QEMU
# that runs from its build tree.
mkdir -p "$WORK/r1d" "$WORK/roms"
printf 'image\n' > "$WORK/r1d/esp.img"
: > "$QEMU_LOG"
out=$(OVMF_DIR="$WORK/ovmf" QEMU_DATA_DIR="$WORK/roms" BOOT_BUILD_DIR="$WORK/r1d" \
	bash "$ROOT/Boot/run.sh" --no-probe 2>&1) ||
	fail "run.sh with QEMU_DATA_DIR failed: $out"
args=$'\n'$(<"$QEMU_LOG")$'\n'
[[ $args == *$'\n'-L$'\n'"$WORK/roms"$'\n'* ]] ||
	fail "run.sh did not give QEMU_DATA_DIR to qemu as -L: $out"

# run.sh: with OVMF_DIR unset it looks under /usr/share/OVMF.
mkdir -p "$WORK/r2"
printf 'image\n' > "$WORK/r2/esp.img"
: > "$QEMU_LOG"
if out=$(env -u OVMF_DIR BOOT_BUILD_DIR="$WORK/r2" \
	bash "$ROOT/Boot/run.sh" --no-probe 2>&1); then
	grep -q -F "file=/usr/share/OVMF/" "$QEMU_LOG" ||
		fail "run.sh default did not use /usr/share/OVMF: $out"
else
	[[ "$out" == *"/usr/share/OVMF"* ]] ||
		fail "run.sh default does not name /usr/share/OVMF: $out"
fi

# run-arm64.sh: AAVMF_DIR names the folder QEMU_EFI.fd is copied from.
mkdir -p "$WORK/a1"
printf 'image\n' > "$WORK/a1/esp-a64.img"
: > "$QEMU_LOG"
# The stub writes no probe lines, so expect-probe.sh ends the script non-zero
# after qemu has run; the arguments logged are what this checks.
out=$(AAVMF_DIR="$WORK/aavmf" BOOT_BUILD_DIR="$WORK/a1" \
	bash "$ROOT/Boot/run-arm64.sh" 2>&1) || true
grep -q -F "file=$WORK/a1/serial-a64-aavmf-code.fd" "$QEMU_LOG" ||
	fail "run-arm64.sh did not boot the copied firmware: $(cat "$QEMU_LOG")"
[[ "$(head -n 1 "$WORK/a1/serial-a64-aavmf-code.fd")" == "AAVMF code" ]] ||
	fail "run-arm64.sh did not copy the firmware from AAVMF_DIR"
if out=$(env -u AAVMF_DIR AAVMF_CODE="$WORK/aavmf/QEMU_EFI.fd" \
	BOOT_BUILD_DIR="$WORK/a1" bash "$ROOT/Boot/run-arm64.sh" 2>&1); then
	fail "run-arm64.sh reused a run directory"
fi
[[ "$out" == *"use a fresh BOOT_BUILD_DIR"* ]] ||
	fail "run-arm64.sh gave an unexpected error: $out"

# run-riscv64.sh: RISCV_EFI_DIR names the folder the edk2 firmware is in.
mkdir -p "$WORK/v1"
printf 'image\n' > "$WORK/v1/esp-r64.img"
: > "$QEMU_LOG"
out=$(RISCV_EFI_DIR="$WORK/riscv" BOOT_BUILD_DIR="$WORK/v1" \
	bash "$ROOT/Boot/run-riscv64.sh" --opensbi "$WORK/files/opensbi.bin" 2>&1) || true
grep -q -F "file=$WORK/riscv/RISCV_VIRT_CODE.fd" "$QEMU_LOG" ||
	fail "run-riscv64.sh did not use RISCV_EFI_DIR: $(cat "$QEMU_LOG")"
grep -q -F "file=$WORK/v1/serial-r64-riscv-vars.fd" "$QEMU_LOG" ||
	fail "run-riscv64.sh did not use the variable-store copy: $(cat "$QEMU_LOG")"
[[ "$(head -n 1 "$WORK/v1/serial-r64-riscv-vars.fd")" == "RISCV vars" ]] ||
	fail "run-riscv64.sh did not copy the variable store from RISCV_EFI_DIR"

# run-xnu.sh: OVMF_DIR names the folder the firmware pair is read from.
mkdir -p "$WORK/x1"
: > "$QEMU_LOG"
out=$(OVMF_DIR="$WORK/ovmf" BOOT_BUILD_DIR="$WORK/x1" \
	bash "$ROOT/Boot/run-xnu.sh" --kernel "$WORK/files/kernel" \
	--loader "$WORK/files/BOOTX64.EFI" --out "$WORK/x1/run" 2>&1) ||
	fail "run-xnu.sh failed: $out"
grep -q -F "file=$WORK/ovmf/OVMF_CODE.fd" "$QEMU_LOG" ||
	fail "run-xnu.sh did not use OVMF_DIR: $(cat "$QEMU_LOG")"
[[ "$out" == *"machine ran for its"* ]] ||
	fail "run-xnu.sh did not report the machine: $out"

# run-xnu-arm64.sh: AAVMF_DIR names the folder the firmware pair is read from.
mkdir -p "$WORK/x2"
: > "$QEMU_LOG"
out=$(AAVMF_DIR="$WORK/pair" BOOT_BUILD_DIR="$WORK/x2" \
	bash "$ROOT/Boot/run-xnu-arm64.sh" --kernel "$WORK/files/kernel" \
	--loader "$WORK/files/BOOTAA64.EFI" --out "$WORK/x2/run" 2>&1) ||
	fail "run-xnu-arm64.sh failed: $out"
grep -q -F "file=$WORK/x2/run/AAVMF_CODE.fd" "$QEMU_LOG" ||
	fail "run-xnu-arm64.sh did not boot the copied firmware: $(cat "$QEMU_LOG")"
[[ "$(head -n 1 "$WORK/x2/run/AAVMF_CODE.fd")" == "AAVMF code" ]] ||
	fail "run-xnu-arm64.sh did not copy the code from AAVMF_DIR"
[[ "$(head -n 1 "$WORK/x2/run/AAVMF_VARS.fd")" == "AAVMF vars" ]] ||
	fail "run-xnu-arm64.sh did not copy the vars from AAVMF_DIR"
[[ "$out" == *"machine ran for its"* ]] ||
	fail "run-xnu-arm64.sh did not report the machine: $out"

# run-xnu-arm64.sh: a QEMU that computes wrongly is refused, and no other.
for version in 8.1.5 8.2.2 8.2.6 8.2.7 9.0.2 9.0.3 9.1.0 10.0.0; do
	mkdir -p "$WORK/v$version"
	want=0
	case $version in 8.1.5 | 8.2.2 | 8.2.6 | 9.0.2) want=1 ;; esac
	status=0
	out=$(QEMU_VERSION=$version AAVMF_DIR="$WORK/pair" BOOT_BUILD_DIR="$WORK/v$version" \
		bash "$ROOT/Boot/run-xnu-arm64.sh" --kernel "$WORK/files/kernel" \
		--loader "$WORK/files/BOOTAA64.EFI" --out "$WORK/v$version/run" 2>&1) || status=1
	[[ "$status" == "$want" ]] || fail "run-xnu-arm64.sh with QEMU $version: status $status: $out"
	[[ "$want" == 0 || "$out" == *LDAPUR* ]] || fail "no reason given for QEMU $version: $out"
done

# run-xnu-arm64.sh: with AAVMF_DIR unset it looks under /usr/share/AAVMF.
mkdir -p "$WORK/x3"
: > "$QEMU_LOG"
if out=$(env -u AAVMF_DIR BOOT_BUILD_DIR="$WORK/x3" \
	bash "$ROOT/Boot/run-xnu-arm64.sh" --kernel "$WORK/files/kernel" \
	--loader "$WORK/files/BOOTAA64.EFI" --out "$WORK/x3/run" 2>&1); then
	grep -q -F "file=$WORK/x3/run/AAVMF_CODE.fd" "$QEMU_LOG" ||
		fail "run-xnu-arm64.sh default did not boot: $(cat "$QEMU_LOG")"
else
	[[ ! -f /usr/share/AAVMF/AAVMF_CODE.fd ]] ||
		fail "run-xnu-arm64.sh failed with the installed firmware: $out"
	[[ "$out" == *"/usr/share/AAVMF"* ]] ||
		fail "run-xnu-arm64.sh default does not name /usr/share/AAVMF: $out"
fi

# image.sh: prints the firmware (-dir options and environment both work).
out=$(AAVMF_DIR="$WORK/aavmf" BOOT_BUILD_DIR="$WORK/i1" \
	bash "$ROOT/Boot/image.sh" --boot-name BOOTAA64.EFI \
	--loader "$WORK/files/BOOTX64.EFI" --kernel "$WORK/files/kernel" \
	--size 34 2>&1) ||
	fail "image.sh BOOTAA64.EFI failed: $out"
[[ "$out" == *"firmware=$WORK/aavmf/QEMU_EFI.fd"* ]] ||
	fail "image.sh BOOTAA64.EFI did not use AAVMF_DIR: $out"

out=$(AAVMF_DIR="$WORK/pair" BOOT_BUILD_DIR="$WORK/i4" \
	bash "$ROOT/Boot/image.sh" --boot-name BOOTAA64.EFI \
	--loader "$WORK/files/BOOTAA64.EFI" --kernel "$WORK/files/kernel" \
	--size 34 2>&1) ||
	fail "image.sh BOOTAA64.EFI failed on a code and variable-store pair: $out"
[[ "$out" == *"firmware=$WORK/pair/AAVMF_CODE.fd"* ]] ||
	fail "image.sh BOOTAA64.EFI did not name the pair's code: $out"

out=$(RISCV_EFI_DIR="$WORK/riscv" BOOT_BUILD_DIR="$WORK/i2" \
	bash "$ROOT/Boot/image.sh" --boot-name BOOTRISCV64.EFI \
	--loader "$WORK/files/BOOTX64.EFI" --kernel "$WORK/files/kernel" \
	--size 34 2>&1) ||
	fail "image.sh BOOTRISCV64.EFI failed: $out"
[[ "$out" == *"firmware=$WORK/riscv/RISCV_VIRT_CODE.fd"* ]] ||
	fail "image.sh BOOTRISCV64.EFI did not use RISCV_EFI_DIR: $out"

out=$(OVMF_DIR="$WORK/ovmf" BOOT_BUILD_DIR="$WORK/i3" \
	bash "$ROOT/Boot/image.sh" --boot-name BOOTX64.EFI \
	--loader "$WORK/files/BOOTX64.EFI" --kernel "$WORK/files/kernel" \
	--size 34 2>&1) ||
	fail "image.sh BOOTX64.EFI failed: $out"
[[ "$out" == *"firmware=$WORK/ovmf/OVMF_CODE.fd"* ]] ||
	fail "image.sh BOOTX64.EFI did not use OVMF_DIR: $out"

echo "firmware-dir: firmware folders come from the environment"
