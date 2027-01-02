#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# Writes only into the directory build.sh made (AGENTS.md); noclobber (-C)
# makes any redirect onto an existing file fail instead of truncating it.
set -C
BUILD=${BOOT_BUILD_DIR:?set BOOT_BUILD_DIR to the directory build.sh printed}
IMAGE="$BUILD/esp.img"
LOG="$BUILD/serial.log"
TIMEOUT=90
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
MEM=512
# --entry names how the kernel in the image is entered. "elf" is the ELF test
# kernel, entered in long mode on the firmware's page tables. "xnu" is a Mach-O
# kernel entered the way XNU is (Docs/BootArgs.md): it runs at the physical
# address it was linked for, so the platform must not keep firmware memory
# there for good, which OVMF does at 8 MB while ACPI S3 is offered
# (Docs/spec/QEMU-MINIMAL-PLATFORM.md); S3 is therefore off for it unless
# --s3 says otherwise.
ENTRY=elf
S3=""
# --no-probe: run the machine and leave the serial log to the caller.
PROBE=1
# --kernelcache: the image holds a boot collection, whose test kernel also
# starts its kext member and logs TESTKERNEL kc kext-start-ok.
KERNELCACHE=0
# --until TEXT: stop the machine once a whole line with TEXT is on the serial
# port, instead of at the time limit. The caller reads the log either way.
UNTIL=""
# --vars FILE: the firmware's variable store. It is made from the template when
# it is not there and kept afterwards, so a later boot finds what an earlier
# one stored. Without it every run starts from an empty store of its own.
KEEP_VARS=""

while [[ $# -gt 0 ]]; do
	case "$1" in
	--image)
		IMAGE="$2"
		shift 2
		;;
	--log)
		LOG="$2"
		shift 2
		;;
	--timeout)
		TIMEOUT="$2"
		shift 2
		;;
	--ovmf-dir)
		OVMF_DIR="$2"
		shift 2
		;;
	--mem)
		MEM="$2"
		shift 2
		;;
	--entry)
		ENTRY="$2"
		shift 2
		;;
	--s3)
		S3="$2"
		shift 2
		;;
	--no-probe)
		PROBE=0
		shift
		;;
	--until)
		UNTIL="$2"
		shift 2
		;;
	--vars)
		KEEP_VARS="$2"
		shift 2
		;;
	--kernelcache)
		KERNELCACHE=1
		shift
		;;
	*)
		echo "run.sh: unknown option $1" >&2
		exit 2
		;;
	esac
done

[[ -f "$IMAGE" ]]
case "$ENTRY" in
elf | xnu) ;;
*)
	echo "run.sh: --entry is elf or xnu, not $ENTRY" >&2
	exit 2
	;;
esac
if [[ -z "$S3" ]]; then
	S3=on
	[[ "$ENTRY" == xnu ]] && S3=off
fi
PLATFORM=()
case "$S3" in
on) ;;
off) PLATFORM+=(-global ICH9-LPC.disable_s3=1) ;;
*)
	echo "run.sh: --s3 is on or off, not $S3" >&2
	exit 2
	;;
esac

OVMF_CODE=""
OVMF_VARS=""
for code in "$OVMF_DIR"/OVMF_CODE_4M.fd "$OVMF_DIR"/OVMF_CODE.fd; do
	if [[ -f "$code" ]]; then
		OVMF_CODE="$code"
		OVMF_VARS="${code/OVMF_CODE/OVMF_VARS}"
		break
	fi
done
if [[ -z "$OVMF_CODE" || ! -f "$OVMF_VARS" ]]; then
	echo "run.sh: no OVMF code+vars pair found in $OVMF_DIR" >&2
	exit 1
fi
WORKDIR=$(dirname "$LOG")
mkdir -p "$WORKDIR"
# The firmware files are named after the log, so runs that share one
# BOOT_BUILD_DIR (one per smoke) do not collide.
if [[ -n "$KEEP_VARS" ]]; then
	VARS="$KEEP_VARS"
	[[ -e "$VARS" ]] || cp "$OVMF_VARS" "$VARS"
else
	VARS="${LOG%.log}-OVMF_VARS.fd"
	[[ ! -e "$VARS" ]] || {
		echo "run.sh: $VARS exists; use a fresh BOOT_BUILD_DIR" >&2
		exit 1
	}
	cp "$OVMF_VARS" "$VARS"
fi

: > "$LOG"
set +e
# A QEMU that is run from the tree it was built in looks for its ROMs (the
# efi-virtio.rom of a virtio-net device, for one) where it would be installed, and
# finds none. QEMU_DATA_DIR names the folder that holds them, as its -L does.
QEMU_DATA=()
if [[ -n "${QEMU_DATA_DIR:-}" ]]; then
	QEMU_DATA=(-L "$QEMU_DATA_DIR")
fi
timeout --foreground "$TIMEOUT" qemu-system-x86_64 \
	${QEMU_DATA[@]+"${QEMU_DATA[@]}"} \
	-machine q35 \
	-cpu max \
	-m "$MEM" \
	-display none \
	-vga "${QEMU_VGA:-none}" \
	-serial "file:$LOG" \
	-monitor none \
	-no-reboot \
	-no-shutdown \
	-drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE" \
	-drive "if=pflash,format=raw,file=$VARS" \
	-drive "format=raw,file=$IMAGE,if=ide" \
	"${PLATFORM[@]}" &
QEMU=$!

# The text is there and its line has come to its end.
seen()
{
	local at
	at=$(grep -a -b -o -m 1 -F -- "$UNTIL" "$LOG") || return 1
	[[ $(tail -c "+$((${at%%:*} + 1))" "$LOG" | wc -l) -gt 0 ]]
}

if [[ -n "$UNTIL" ]]; then
	while kill -0 "$QEMU" 2>/dev/null; do
		if seen; then
			kill "$QEMU" 2>/dev/null || true
			break
		fi
		sleep 0.5
	done
fi
STATUS=0
wait "$QEMU" || STATUS=$?
set -e
# 143: this script stopped the machine after --until.
[[ -n "$UNTIL" && $STATUS -eq 143 ]] && STATUS=124

if [[ $STATUS -ne 0 && $STATUS -ne 124 ]]; then
	echo "run.sh: qemu exited with status $STATUS" >&2
	echo "---- captured serial ----" >&2
	cat "$LOG" >&2
	exit "$STATUS"
fi

if [[ "$PROBE" == 0 ]]; then
	echo "run.sh: qemu status $STATUS, serial log $LOG"
	exit 0
fi

HANDOFF="x86_64-$ENTRY"
[[ "$ENTRY" == xnu && "$KERNELCACHE" == 1 ]] && HANDOFF="x86_64-xnu-kc"
bash "$ROOT/expect-probe.sh" "$LOG" "run.sh (qemu status $STATUS)" \
	revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci "$HANDOFF"
