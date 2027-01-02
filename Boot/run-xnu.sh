#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot an x86_64 XNU (a kernel or a kernel collection) under QEMU and OVMF on
# the platform Docs/spec/QEMU-MINIMAL-PLATFORM.md describes for it. run.sh
# stays what the test-kernel smokes use; this script differs from it where
# XNU does:
#
#   -cpu Skylake-Client
#                    XNU refuses a processor it does not know ("Unsupported
#                    CPU", osfmk/i386/cpuid.c): GenuineIntel, family 6, and a
#                    model from its list. QEMU's "max" is none of them under
#                    TCG. Skylake-Client is the model the platform design
#                    names (S06, ADR-20). Under TCG it has no CPUID leaf 15H,
#                    which stock osfmk/i386/tsc.c divides by for this family,
#                    so it needs the kernel to take the TSC frequency from
#                    the loader's /efi/platform TSCFrequency (the
#                    x86-cpu-vendor patch of S06). The Nehalem-to-Broadwell
#                    models fail too: tsc.c takes their bus ratio from
#                    MSR_PLATFORM_INFO, which TCG reads as 0, and divides by
#                    it. --cpu Penryn selects the one family whose stock path
#                    survives TCG: it multiplies FSBFrequency by the ratio
#                    QEMU reports in IA32_PERF_STS (4), so that kernel boots
#                    with a time base that runs at the wrong rate.
#   virtio-rng-pci   OVMF offers EFI_RNG_PROTOCOL once the machine has this
#                    device, and the loader mixes it into the random seed XNU
#                    needs. With --cpu Penryn, which has no RDRAND or RDSEED,
#                    it is the only source; without any source the loader
#                    refuses to boot rather than invent a seed.
#   disable_s3=1     XNU runs at the physical address it was linked for.
#                    While ACPI S3 is offered OVMF keeps memory at 8 MB for
#                    good, in the middle of that range, and the loader
#                    refuses the placement (Docs/BootArgs.md, "Placement").
#
# The kernel's command line is the line the image's boot manifest signs
# (--boot-args). The default is the smoke line of the
# boot design: debug=0x4e (DB_PRT, DB_NMI, DB_KPRT and DB_ARP of
# osfmk/kern/debug.h: panics and kprintf go to the serial port), serial=3
# (serial console, output and input), -v (verbose boot), keepsyms=1 (symbol
# names in backtraces). --boot-args replaces all of it.
#
# usage: run-xnu.sh --kernel PATH --out NEWDIR [--loader BOOTX64.EFI]
#                   [--boot-args LINE] [--policy WORD] [--manifest FILE] [--cpu MODEL] [--mem SIZE] [--smp N]
#                   [--timeout SECONDS] [--until TEXT [--restarts N]] [--ovmf-dir DIR]
#                   [--disk IMAGE]... [--vars FILE] [--may-restart]
#
# --vars FILE is the firmware's variable store, used where it is: made from
# the firmware's own when there is none yet and otherwise kept, so that a
# later run finds what an earlier one stored. --may-restart lets the machine
# restart itself and go on, and --until still waits for TEXT once; with
# --restarts N it waits for TEXT once for each of the N + 1 starts.
#
# Everything is written into NEWDIR, which must not exist: the boot image,
# the firmware's variable store and serial.log. Without --loader the loader
# is built there first. The machine runs until --timeout (default 120 s) or,
# with --until, until TEXT appears in the serial log.
#
# exit status: 0 the machine ran (and, with --until, TEXT appeared);
#              1 TEXT did not appear before the timeout, or QEMU failed;
#              2 usage.
#
# QEMU_ARGS adds QEMU options, as for run-xnu-arm64.sh.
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
BOOT_ARGS="debug=0x4e serial=3 -v keepsyms=1"
CPU=Skylake-Client
MEM=2G
SMP=1
TIMEOUT=120
UNTIL=""
# The policy word of the image's boot manifest (Docs/design/BOOT-TRUST.md):
# developer mode with the kernel debugger, which the default line asks for.
# A root that is not sealed needs 0x15. A kernel that cannot be moved, such as
# the loader's test kernel, needs bit 3 as well, a fixed address: 0xd.
POLICY=0x5
# --manifest FILE puts a manifest that was signed elsewhere on the image, in
# place of one made here from --boot-args and --policy: a test signs once and
# then changes a file.
MANIFEST=""
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}

usage() {
	echo "usage: run-xnu.sh --kernel PATH --out NEWDIR [--ramdisk PATH] [--trustcache PATH]" >&2
	echo "                  [--loader BOOTX64.EFI]" >&2
	echo "                  [--boot-args LINE] [--policy WORD] [--manifest FILE] [--cpu MODEL] [--mem SIZE] [--smp N]" >&2
	echo "                  [--disk IMAGE]... [--nic] [--timeout SECONDS]" >&2
	echo "                  [--vars FILE] [--may-restart]" >&2
	echo "                  [--until TEXT [--restarts N]] [--ovmf-dir DIR]" >&2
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
	--timeout) TIMEOUT="$2" ;;
	--until) UNTIL="$2" ;;
	--restarts) RESTARTS="$2" ;;
	--ovmf-dir) OVMF_DIR="$2" ;;
	*)
		echo "run-xnu.sh: unknown option $1" >&2
		usage
		;;
	esac
	shift 2
done
[[ -n "$KERNEL" && -n "$OUT" ]] || usage
[[ -f "$KERNEL" ]] || {
	echo "run-xnu.sh: no kernel at $KERNEL" >&2
	exit 2
}
if [[ -n "$RAMDISK" ]]; then
	[[ -f "$RAMDISK" ]] || {
		echo "run-xnu.sh: no ramdisk at $RAMDISK" >&2
		exit 2
	}
	case " $BOOT_ARGS " in
	*" rd="*) ;;
	*) BOOT_ARGS="$BOOT_ARGS rd=md0" ;;
	esac
fi
if [[ -n "$TRUSTCACHE" && ! -f "$TRUSTCACHE" ]]; then
	echo "run-xnu.sh: no trust cache at $TRUSTCACHE" >&2
	exit 2
fi
# Each --disk is an NVMe controller with the raw image as its namespace. The
# machine writes to the image itself, so that another run finds what it wrote.
disk_opt=()
for disk in "${DISKS[@]+"${DISKS[@]}"}"; do
	[[ -f "$disk" ]] || {
		echo "run-xnu.sh: no disk image at $disk" >&2
		exit 2
	}
	id=nvme$((${#disk_opt[@]} / 4))
	disk_opt+=(-drive "if=none,id=$id,format=raw,file=$disk" -device "nvme,drive=$id,serial=$id")
done
# A QEMU e1000e (Intel 82574L) on the PCIe root, for the IO82574L driver.
nic_opt=()
[[ $NIC = 1 ]] && nic_opt=(-nic none -device "e1000e,mac=52:54:00:12:34:56")
[[ ! -e "$OUT" ]] || {
	echo "run-xnu.sh: $OUT exists; every run gets a new directory" >&2
	exit 2
}
case "$BOOT_ARGS" in
*$'\n'*)
	echo "run-xnu.sh: --boot-args is one line" >&2
	exit 2
	;;
esac
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)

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
	echo "run-xnu.sh: no OVMF code+vars pair found in $OVMF_DIR" >&2
	exit 1
fi

export BOOT_BUILD_DIR=$OUT
if [[ -z "$LOADER" ]]; then
	paths=$(bash "$ROOT/build.sh")
	while IFS= read -r line; do
		if [[ $line == loader=* ]]; then
			LOADER=${line#loader=}
			break
		fi
	done <<<"$paths"
fi
[[ -f "$LOADER" ]] || {
	echo "run-xnu.sh: no loader at ${LOADER:-<none built>}" >&2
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
	--ovmf-dir "$OVMF_DIR" \
	--output "$OUT/esp.img" >/dev/null

LOG="$OUT/serial.log"
# The variable store: the run's own new copy, or the one --vars names, which
# is made from the firmware's when it is not there yet and kept as it is
# when it is.
[[ -n "$VARS" ]] || VARS=$OUT/OVMF_VARS.fd
[[ -f "$VARS" ]] || cp "$OVMF_VARS" "$VARS"
: >"$LOG"
echo "run-xnu.sh: cpu=$CPU mem=$MEM smp=$SMP boot-args='$BOOT_ARGS'"
echo "run-xnu.sh: serial log $LOG"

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
timeout --foreground "$TIMEOUT" qemu-system-x86_64 \
	${QEMU_DATA[@]+"${QEMU_DATA[@]}"} \
	-machine q35 \
	-accel "$accel" \
	-global ICH9-LPC.disable_s3=1 \
	-cpu "$CPU" \
	-smp "$SMP" \
	-m "$MEM" \
	-device virtio-rng-pci \
	-display none \
	-vga none \
	-serial "file:$LOG" \
	-monitor stdio \
	"${reboot_opt[@]}" \
	-no-shutdown \
	-drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE" \
	-drive "if=pflash,format=raw,file=$VARS" \
	-drive "format=raw,file=$OUT/esp.img,if=ide" \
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
	echo "run-xnu.sh: the loader refused this kernel: it cannot be moved (no relocation records, or kexts without chained fixups) and the policy does not fix its address." >&2
	echo "run-xnu.sh: boot it with --policy 0xd: this script's policy 0x5 (developer mode, kernel debugger) plus bit 3, a fixed address. Boot/image.sh signs with 0xf by default, which is the same plus bit 1, the operator's arguments from boot.cfg." >&2
	exit 1
fi
if [[ -n "$UNTIL" && "$found" == 0 ]] && seen; then
	found=1
fi

# 124: the timeout ended the machine; 143: this script did, after --until.
if [[ $STATUS -ne 0 && $STATUS -ne 124 && $STATUS -ne 143 ]]; then
	echo "run-xnu.sh: qemu exited with status $STATUS" >&2
	exit 1
fi
if [[ -n "$UNTIL" ]]; then
	if [[ "$found" == 1 ]]; then
		echo "run-xnu.sh: '$UNTIL' reached"
		exit 0
	fi
	echo "run-xnu.sh: '$UNTIL' not reached within $TIMEOUT s; last lines of $LOG:" >&2
	tail -n 40 "$LOG" >&2
	if [[ $asked == 1 ]]; then
		echo "run-xnu.sh: the processors at the time limit ($OUT/monitor.log):" >&2
		tr -d '\r' <"$OUT/monitor.log" | tail -n 200 >&2
	fi
	exit 1
fi
echo "run-xnu.sh: machine ran for its $TIMEOUT s (qemu status $STATUS)"
