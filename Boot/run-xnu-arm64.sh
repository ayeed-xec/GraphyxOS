#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot an arm64 XNU built for the VIRTBOARD board (ADR-166; a kernel or a kernel
# collection) under QEMU's virt machine and AAVMF, the way
# design-arm64-board.md 4.5 fixes it:
#
#   -machine virt,gic-version=3,virtualization=off,secure=off,acpi=off
#                    GICv3 (VIRTBOARD.h), the kernel entered at EL1 with PSCI
#                    over hvc, group 0 reaching non-secure EL1 as FIQ, and no
#                    ACPI tables, so AAVMF publishes the FDT the loader turns
#                    into the Apple device tree (Boot/loader/adt-arm64.c).
#   -cpu max -accel tcg,thread=multi
#                    a CPU with the 16K granule, BTI and PAN the board needs,
#                    and a host thread for each: one for all hides races. One
#                    processor has plain tcg, because -icount refuses threads.
#
# QEMU before 8.2.7, and 9.0 before 9.0.3, reads the offset of LDAPUR and STLUR
# as unsigned: programs run, and compute wrong results. It is refused here.
#
# Same options and outputs as run-xnu.sh, with --aavmf-dir in place of
# --ovmf-dir. --dtb gives the firmware FILE as the machine's device tree, which
# says what processors there are, whatever --smp made. QEMU_ARGS adds QEMU options
# for debugging (-d int, -s).
set -euo pipefail
set -C

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
KERNEL=""
RAMDISK=""
DISKS=()
NIC=0
RESTARTS=0
MAY_RESTART=0
VARS=""
TRUSTCACHE=""
OUT=""
LOADER=""
DTB=""
# -noprogress: the machine has no framebuffer, and with a 0x0 display
# pe_init.c's progress-indicator placement asserts (*delta >= 0) on DEVELOPMENT.
# ml-timeout-global-scale: the DEVELOPMENT kernel panics when one interrupt takes
# longer than Apple's hardware allows (35.5 ms); emulation on a busy host exceeds
# that, so the limits are stretched by the kernel's own factor, not turned off.
BOOT_ARGS="debug=0x14e serial=3 -v keepsyms=1 -noprogress ml-timeout-global-scale=20"
CPU=max
MEM=2G
SMP=1
TIMEOUT=120
UNTIL=""
# The policy word of the image's boot manifest (Docs/design/BOOT-TRUST.md):
# developer mode with the kernel debugger, which the default line asks for.
# A root that is not sealed needs 0x15.
POLICY=0x5
# --manifest FILE puts a manifest that was signed elsewhere on the image, in
# place of one made here from --boot-args and --policy: a test signs once and
# then changes a file.
MANIFEST=""
AAVMF_DIR=${AAVMF_DIR:-/usr/share/AAVMF}

usage() {
	echo "usage: run-xnu-arm64.sh --kernel PATH --out NEWDIR [--ramdisk PATH] [--trustcache PATH]" >&2
	echo "                  [--loader BOOTAA64.EFI]" >&2
	echo "                  [--boot-args LINE] [--policy WORD] [--manifest FILE] [--cpu MODEL] [--mem SIZE] [--smp N]" >&2
	echo "                  [--dtb FILE] [--disk IMAGE]... [--nic] [--timeout SECONDS]" >&2
	echo "                  [--vars FILE] [--may-restart]" >&2
	echo "                  [--until TEXT [--restarts N]] [--aavmf-dir DIR]" >&2
	exit 2
}

while [[ $# -gt 0 ]]; do
	[[ $# -ge 2 ]] || usage
	case "$1" in
	--kernel) KERNEL="$2" ;;
	--ramdisk) RAMDISK="$2" ;;
	--trustcache) TRUSTCACHE="$2" ;;
	--disk) DISKS+=("$2") ;;
	--nic) NIC=1; shift; continue ;;
	--may-restart) MAY_RESTART=1; shift; continue ;;
	--vars) VARS="$2" ;;
	--out) OUT="$2" ;;
	--loader) LOADER="$2" ;;
	--boot-args) BOOT_ARGS="$2" ;;
	--policy) POLICY="$2" ;;
	--manifest) MANIFEST="$2" ;;
	--cpu) CPU="$2" ;;
	--mem) MEM="$2" ;;
	--smp) SMP="$2" ;;
	--dtb) DTB="$2" ;;
	--timeout) TIMEOUT="$2" ;;
	--until) UNTIL="$2" ;;
	--restarts) RESTARTS="$2" ;;
	--aavmf-dir) AAVMF_DIR="$2" ;;
	*)
		echo "run-xnu-arm64.sh: unknown option $1" >&2
		usage
		;;
	esac
	shift 2
done
[[ -n "$KERNEL" && -n "$OUT" ]] || usage
# The version of QEMU as one number: 8.2.10 is 80210.
version=$(qemu-system-aarch64 --version | head -n 1)
[[ $version =~ version\ ([0-9]+)\.([0-9]+)\.([0-9]+) ]] || {
	echo "run-xnu-arm64.sh: cannot read QEMU's version from: $version" >&2
	exit 1
}
release=$((BASH_REMATCH[1] * 10000 + BASH_REMATCH[2] * 100 + BASH_REMATCH[3]))
if ((release < 80207 || (release >= 90000 && release < 90003))); then
	echo "run-xnu-arm64.sh: ${BASH_REMATCH[0]} of QEMU runs LDAPUR and STLUR wrongly;" \
		"use 8.2.7 or later (Tools/ci/Containerfile builds it)" >&2
	exit 1
fi
[[ -f "$KERNEL" ]] || {
	echo "run-xnu-arm64.sh: no kernel at $KERNEL" >&2
	exit 2
}
if [[ -n "$RAMDISK" ]]; then
	[[ -f "$RAMDISK" ]] || {
		echo "run-xnu-arm64.sh: no ramdisk at $RAMDISK" >&2
		exit 2
	}
	case " $BOOT_ARGS " in
	*" rd="*) ;;
	*) BOOT_ARGS="$BOOT_ARGS rd=md0" ;;
	esac
fi
dtb_opt=()
if [[ -n "$DTB" ]]; then
	[[ -f "$DTB" ]] || {
		echo "run-xnu-arm64.sh: no device tree at $DTB" >&2
		exit 2
	}
	dtb_opt=(-dtb "$DTB")
fi
if [[ -n "$TRUSTCACHE" && ! -f "$TRUSTCACHE" ]]; then
	echo "run-xnu-arm64.sh: no trust cache at $TRUSTCACHE" >&2
	exit 2
fi
# Each --disk is an NVMe controller with the raw image as its namespace. The
# machine writes to the image itself, so that another run finds what it wrote.
disk_opt=()
for disk in "${DISKS[@]+"${DISKS[@]}"}"; do
	[[ -f "$disk" ]] || {
		echo "run-xnu-arm64.sh: no disk image at $disk" >&2
		exit 2
	}
	id=nvme$((${#disk_opt[@]} / 4))
	disk_opt+=(-drive "if=none,id=$id,format=raw,file=$disk" -device "nvme,drive=$id,serial=$id")
done
# A QEMU e1000e (Intel 82574L) on the PCIe root, for the IO82574L driver.
nic_opt=()
[[ $NIC = 1 ]] && nic_opt=(-nic none -device "e1000e,mac=52:54:00:12:34:56")
[[ ! -e "$OUT" ]] || {
	echo "run-xnu-arm64.sh: $OUT exists; every run gets a new directory" >&2
	exit 2
}
case "$BOOT_ARGS" in
*$'\n'*)
	echo "run-xnu-arm64.sh: --boot-args is one line" >&2
	exit 2
	;;
esac
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)

AAVMF_CODE=$AAVMF_DIR/AAVMF_CODE.no-secboot.fd
[[ -f "$AAVMF_CODE" ]] || AAVMF_CODE=$AAVMF_DIR/AAVMF_CODE.fd
AAVMF_VARS=$AAVMF_DIR/AAVMF_VARS.fd
if [[ ! -f "$AAVMF_CODE" || ! -f "$AAVMF_VARS" ]]; then
	echo "run-xnu-arm64.sh: no AAVMF code+vars pair found in $AAVMF_DIR" >&2
	exit 1
fi

export BOOT_BUILD_DIR=$OUT
if [[ -z "$LOADER" ]]; then
	paths=$(bash "$ROOT/build.sh")
	while IFS= read -r line; do
		if [[ $line == loader-aarch64=* ]]; then
			LOADER=${line#loader-aarch64=}
			break
		fi
	done <<<"$paths"
fi
[[ -f "$LOADER" ]] || {
	echo "run-xnu-arm64.sh: no loader at ${LOADER:-<none built>}" >&2
	exit 1
}

# The volume holds the loader, the kernel and the configuration; sized in MiB
# from the kernel, with room for the file system's own tables.
kernel_bytes=$(wc -c <"$KERNEL")
ramdisk_bytes=0
ramdisk_opt=()
if [[ -n "$RAMDISK" ]]; then
	ramdisk_bytes=$(wc -c <"$RAMDISK")
	ramdisk_opt=(--ramdisk "$RAMDISK")
fi
if [[ -n "$TRUSTCACHE" ]]; then
	ramdisk_opt+=(--trustcache "$TRUSTCACHE")
fi
image_mib=$(((kernel_bytes + ramdisk_bytes) / 1048576 + 34))
manifest_opt=()
[[ -z "$MANIFEST" ]] || manifest_opt=(--manifest "$MANIFEST")
bash "$ROOT/image.sh" \
	--loader "$LOADER" \
	--kernel "$KERNEL" \
	"${ramdisk_opt[@]}" \
	--command-line "$BOOT_ARGS" \
	--policy "$POLICY" \
	"${manifest_opt[@]+"${manifest_opt[@]}"}" \
	--size "$image_mib" \
	--boot-name BOOTAA64.EFI \
	--aavmf-dir "$AAVMF_DIR" \
	--output "$OUT/esp.img" >/dev/null

LOG="$OUT/serial.log"
# Firmware copies in the run's own new directory, padded to the pflash size.
cp "$AAVMF_CODE" "$OUT/AAVMF_CODE.fd"
truncate -s 64M "$OUT/AAVMF_CODE.fd"
# The variable store: the run's own new copy, or the one --vars names, which
# is made from the firmware's when it is not there yet and kept as it is
# when it is. Behind the firmware's variables the same flash holds the
# kernel's (Docs/design/platform-nvram.md).
[[ -n "$VARS" ]] || VARS=$OUT/AAVMF_VARS.fd
if [[ ! -f "$VARS" ]]; then
	cp "$AAVMF_VARS" "$VARS"
	truncate -s 64M "$VARS"
fi
: >"$LOG"
echo "run-xnu-arm64.sh: cpu=$CPU mem=$MEM smp=$SMP boot-args='$BOOT_ARGS'"
echo "run-xnu-arm64.sh: serial log $LOG"

# One host thread for each processor. -icount, which counts instructions, refuses to have them.
accel=tcg
[[ "$SMP" -eq 1 ]] || accel=tcg,thread=multi

# Without --restarts or --may-restart a machine that restarts stands still, so that a loop
# is not missed.
reboot_opt=(-no-reboot)
[[ "$RESTARTS" -eq 0 && "$MAY_RESTART" -eq 0 ]] || reboot_opt=()

# A QEMU that is run from the tree it was built in looks for its ROMs (the
# efi-virtio.rom of a virtio-net device, for one) where it would be installed, and
# finds none. QEMU_DATA_DIR names the folder that holds them, as its -L does.
QEMU_DATA=()
if [[ -n "${QEMU_DATA_DIR:-}" ]]; then
	QEMU_DATA=(-L "$QEMU_DATA_DIR")
fi

# QEMU's monitor reads from a pipe this script holds, so that a machine that
# runs into the time limit can be asked where its processors are before it is
# ended ($OUT/monitor.log).
mkfifo "$OUT/monitor.in"
started=$SECONDS
timeout --foreground "$TIMEOUT" qemu-system-aarch64 \
	${QEMU_DATA[@]+"${QEMU_DATA[@]}"} \
	-machine virt,gic-version=3,virtualization=off,secure=off,acpi=off \
	-accel "$accel" \
	-cpu "$CPU" \
	-smp "$SMP" \
	-m "$MEM" \
	-display none \
	-serial "file:$LOG" \
	-monitor stdio \
	"${reboot_opt[@]}" \
	-no-shutdown \
	-drive "if=pflash,format=raw,readonly=on,file=$OUT/AAVMF_CODE.fd" \
	-drive "if=pflash,format=raw,file=$VARS" \
	-drive "if=none,file=$OUT/esp.img,format=raw,id=hd0" \
	-device virtio-blk-device,drive=hd0 \
	-device virtio-rng-device \
	"${dtb_opt[@]}" \
	${QEMU_ARGS:+$QEMU_ARGS} \
	"${disk_opt[@]}" \
	"${nic_opt[@]}" <"$OUT/monitor.in" >"$OUT/monitor.log" &
QEMU=$!
exec 9>"$OUT/monitor.in"

# The text is there, once for each start of the machine (--restarts), and the line of the last
# one has come to its end: the kernel writes a line in pieces, and whoever reads the log wants
# all of it.
seen() {
	local at
	at=$(grep -a -b -o -F -- "$UNTIL" "$LOG" | tail -n "+$((RESTARTS + 1))" | head -n 1) || true
	[[ -n "$at" ]] || return 1
	[[ $(tail -c "+$((${at%%:*} + 1))" "$LOG" | wc -l) -gt 0 ]]
}

found=0
asked=0
if [[ -n "$UNTIL" ]]; then
	# Stop the machine as soon as the text is on the serial port; the
	# timeout above still ends a machine that never prints it.
	while kill -0 "$QEMU" 2>/dev/null; do
		if seen; then
			found=1
			kill "$QEMU" 2>/dev/null || true
			break
		fi
		# Five seconds before the limit: every processor's registers.
		if [[ $asked == 0 && $((SECONDS - started)) -ge $((TIMEOUT - 5)) ]]; then
			asked=1
			printf 'stop\ninfo status\ninfo registers -a\ncont\n' >&9 || true
		fi
		# A refusal the loader explains is final: there is nothing to wait for.
		if grep -aq 'LOADER ERR slide fixed-kernel' "$LOG"; then
			kill "$QEMU" 2>/dev/null || true
			break
		fi
		sleep 1
	done
fi
STATUS=0
wait "$QEMU" || STATUS=$?
# The loader draws the kernel's address at every boot and refuses a kernel that
# cannot be moved (Docs/design/BOOT-TRUST.md section 10). xnu's collection can
# be; the loader's test kernels cannot. Say what to do about it.
if grep -aq 'LOADER ERR slide fixed-kernel' "$LOG"; then
	echo "run-xnu-arm64.sh: the loader refused this kernel: it cannot be moved (no relocation records, or kexts without chained fixups) and the policy does not fix its address." >&2
	echo "run-xnu-arm64.sh: boot it with --policy 0xd: this script's policy 0x5 (developer mode, kernel debugger) plus bit 3, a fixed address. Boot/image.sh signs with 0xf by default, which is the same plus bit 1, the operator's arguments from boot.cfg." >&2
	exit 1
fi
if [[ -n "$UNTIL" && "$found" == 0 ]] && seen; then
	found=1
fi

# 124: the timeout ended the machine; 143: this script did, after --until.
if [[ $STATUS -ne 0 && $STATUS -ne 124 && $STATUS -ne 143 ]]; then
	echo "run-xnu-arm64.sh: qemu exited with status $STATUS" >&2
	exit 1
fi
if [[ -n "$UNTIL" ]]; then
	if [[ "$found" == 1 ]]; then
		echo "run-xnu-arm64.sh: '$UNTIL' reached"
		exit 0
	fi
	echo "run-xnu-arm64.sh: '$UNTIL' not reached within $TIMEOUT s; last lines of $LOG:" >&2
	tail -n 40 "$LOG" >&2
	if [[ $asked == 1 ]]; then
		echo "run-xnu-arm64.sh: the processors at the time limit ($OUT/monitor.log):" >&2
		tr -d '\r' <"$OUT/monitor.log" | tail -n 200 >&2
	fi
	exit 1
fi
echo "run-xnu-arm64.sh: machine ran for its $TIMEOUT s (qemu status $STATUS)"
