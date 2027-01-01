#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# Writes only into the directory build.sh made (AGENTS.md); noclobber (-C)
# makes any redirect onto an existing file fail instead of truncating it.
set -C
BUILD=${BOOT_BUILD_DIR:?set BOOT_BUILD_DIR to the directory build.sh printed}
LOADER="$BUILD/BOOTX64.EFI"
KERNEL=""
TEST_KERNEL=""
KERNELCACHE=""
RAMDISK=""
TRUSTCACHE=""
OUTPUT=""
SIZE=34
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
AAVMF_DIR=${AAVMF_DIR:-/usr/share/qemu-efi-aarch64}
RISCV_EFI_DIR=${RISCV_EFI_DIR:-/usr/share/qemu-efi-riscv64}
BOOT_NAME=BOOTX64.EFI
STARTUP=""
CONFIG=""
# The boot manifest (Docs/design/BOOT-TRUST.md). Every image carries one: the
# loader starts nothing without it. The default is what the harness needs, a
# developer image signed with this build's key: developer mode, operator
# arguments (\boot.cfg), the kernel debugger, and a fixed address, because the
# loader's test kernels cannot be moved (BOOT-TRUST.md section 10): policy 0xf.
COMMAND_LINE=""
POLICY=0xf
EPOCH=0
KEY_ID=2
SEED=""
MANIFEST=""
NO_MANIFEST=0

while [[ $# -gt 0 ]]; do
	case "$1" in
	--loader)
		LOADER="$2"
		shift 2
		;;
	--kernel)
		KERNEL="$2"
		shift 2
		;;
	--test-kernel)
		TEST_KERNEL="$2"
		shift 2
		;;
	--kernelcache)
		KERNELCACHE="$2"
		shift 2
		;;
	--ramdisk)
		RAMDISK="$2"
		shift 2
		;;
	--trustcache)
		TRUSTCACHE="$2"
		shift 2
		;;
	--output)
		OUTPUT="$2"
		shift 2
		;;
	--size)
		SIZE="$2"
		shift 2
		;;
	--ovmf-dir)
		OVMF_DIR="$2"
		shift 2
		;;
	--aavmf-dir)
		AAVMF_DIR="$2"
		shift 2
		;;
	--boot-name)
		BOOT_NAME="$2"
		shift 2
		;;
	--startup)
		STARTUP="$2"
		shift 2
		;;
	--config)
		CONFIG="$2"
		shift 2
		;;
	--command-line)
		COMMAND_LINE="$2"
		shift 2
		;;
	--policy)
		POLICY="$2"
		shift 2
		;;
	--epoch)
		EPOCH="$2"
		shift 2
		;;
	--key-id)
		KEY_ID="$2"
		shift 2
		;;
	--seed)
		SEED="$2"
		shift 2
		;;
	--manifest)
		# A manifest made elsewhere, as it is: for tests of refusals.
		MANIFEST="$2"
		shift 2
		;;
	--no-manifest)
		NO_MANIFEST=1
		shift
		;;
	*)
		echo "image.sh: unknown option $1" >&2
		exit 2
		;;
	esac
done

if [[ -z "$KERNEL" && -z "$TEST_KERNEL" && -z "$KERNELCACHE" ]]; then
	echo "image.sh: need --kernel PATH, --test-kernel PATH or --kernelcache PATH" >&2
	exit 2
fi
if [[ -z "$OUTPUT" ]]; then
	OUTPUT="$BUILD/esp.img"
fi
[[ ! -e "$OUTPUT" ]] || {
	echo "image.sh: $OUTPUT exists; use a fresh BOOT_BUILD_DIR" >&2
	exit 1
}
mkdir -p "$(dirname "$OUTPUT")"

MKFAT="$BUILD/mkfat"
if [[ ! -x "$MKFAT" ]]; then
	mkdir -p "$BUILD"
	clang -O2 -Wall -o "$MKFAT" "$ROOT/mkfat/mkfat.c"
fi

# The kernel has one name on the volume whatever its format: a collection,
# a bare Mach-O or an ELF test kernel.
KERNEL_FILE="$KERNELCACHE"
[[ -n "$KERNEL_FILE" ]] || KERNEL_FILE="$KERNEL"
[[ -n "$KERNEL_FILE" ]] || KERNEL_FILE="$TEST_KERNEL"
[[ -f "$KERNEL_FILE" ]] || {
	echo "image.sh: no kernel at $KERNEL_FILE" >&2
	exit 2
}

ESP_FILES=("EFI/BOOT/$BOOT_NAME" "$LOADER" "SYSTEM/KERNELCACHE" "$KERNEL_FILE")
if [[ -n "$RAMDISK" ]]; then
	[[ -f "$RAMDISK" ]] || {
		echo "image.sh: no ramdisk at $RAMDISK" >&2
		exit 2
	}
	ESP_FILES+=("SYSTEM/RAMDISK.DMG" "$RAMDISK")
fi
if [[ -n "$TRUSTCACHE" ]]; then
	# The loader publishes \system\trustcache.img as the static trust cache
	# (/chosen/memory-map TrustCache, ADR-165).
	[[ -f "$TRUSTCACHE" ]] || {
		echo "image.sh: no trust cache at $TRUSTCACHE" >&2
		exit 2
	}
	ESP_FILES+=("SYSTEM/TRUSTCACHE.IMG" "$TRUSTCACHE")
fi
if [[ -n "$CONFIG" ]]; then
	# The loader reads \boot.cfg from this volume for its boot arguments.
	[[ -f "$CONFIG" ]] || {
		echo "image.sh: --config $CONFIG is not a file" >&2
		exit 2
	}
	ESP_FILES+=("BOOT.CFG" "$CONFIG")
fi
if [[ -n "$STARTUP" ]]; then
	STARTUP_SCRIPT="$BUILD/startup.nsh"
	printf '%s\r\n' "$STARTUP" >"$STARTUP_SCRIPT"
	ESP_FILES+=("STARTUP.NSH" "$STARTUP_SCRIPT")
fi
if [[ "$NO_MANIFEST" == 0 ]]; then
	if [[ -z "$MANIFEST" ]]; then
		# The key and the tool of the build the loader came from.
		LOADER_DIR=$(dirname "$LOADER")
		[[ -n "$SEED" ]] || SEED="$LOADER_DIR/boot-key.seed"
		MKMANIFEST="$LOADER_DIR/mkmanifest"
		[[ -x "$MKMANIFEST" ]] || MKMANIFEST="$BUILD/mkmanifest"
		case "$BOOT_NAME" in
		BOOTAA64.EFI) MANIFEST_ARCH=arm64 ;;
		BOOTRISCV64.EFI) MANIFEST_ARCH=riscv64 ;;
		*) MANIFEST_ARCH=x86_64 ;;
		esac
		MANIFEST=$(mktemp "$(dirname "$OUTPUT")/boot.manifest.XXXXXX")
		sign=("$MKMANIFEST" sign --arch "$MANIFEST_ARCH" --key-id "$KEY_ID" --seed "$SEED"
			--epoch "$EPOCH" --policy "$POLICY" --command-line "$COMMAND_LINE"
			--kernel "$KERNEL_FILE" --out "$MANIFEST")
		[[ -z "$TRUSTCACHE" ]] || sign+=(--trust-cache "$TRUSTCACHE")
		[[ -z "$RAMDISK" ]] || sign+=(--ramdisk "$RAMDISK")
		"${sign[@]}"
	fi
	ESP_FILES+=("SYSTEM/BOOT.MANIFEST" "$MANIFEST")
fi
"$MKFAT" "$OUTPUT" "$SIZE" "${ESP_FILES[@]}"

FIRMWARE=""
case "$BOOT_NAME" in
BOOTX64.EFI)
	for candidate in "$OVMF_DIR"/OVMF_CODE_4M.fd "$OVMF_DIR"/OVMF_CODE.fd; do
		if [[ -f "$candidate" ]]; then
			FIRMWARE="$candidate"
			break
		fi
	done
	[[ -n "$FIRMWARE" ]] || {
		echo "image.sh: no OVMF firmware found in $OVMF_DIR" >&2
		exit 1
	}
	;;
BOOTAA64.EFI)
	# Installed either as QEMU_EFI.fd or as a code and variable-store pair.
	FIRMWARE=""
	for candidate in "$AAVMF_DIR"/QEMU_EFI.fd "$AAVMF_DIR"/AAVMF_CODE.no-secboot.fd \
		"$AAVMF_DIR"/AAVMF_CODE.fd; do
		if [[ -f "$candidate" ]]; then
			FIRMWARE="$candidate"
			break
		fi
	done
	if [[ -z "$FIRMWARE" ]]; then
		echo "image.sh: no AAVMF firmware found in $AAVMF_DIR" >&2
		exit 1
	fi
	;;
BOOTRISCV64.EFI)
	FIRMWARE="$RISCV_EFI_DIR/RISCV_VIRT_CODE.fd"
	[[ -f "$FIRMWARE" ]] || {
		echo "image.sh: no RISC-V edk2 firmware found at $FIRMWARE" >&2
		exit 1
	}
	;;
*)
	echo "image.sh: unsupported boot name $BOOT_NAME" >&2
	exit 2
	;;
esac

printf 'esp_image=%s\nfirmware=%s\nkernel=%s\n' "$OUTPUT" "$FIRMWARE" "$KERNEL_FILE"
