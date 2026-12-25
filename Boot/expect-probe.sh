#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Decide whether a test-kernel serial log is a passing boot smoke.
#
# The test kernel always ends in a structured panic, so the presence of a panic
# block says nothing on its own (BUG-26). A boot passes only when the kernel's
# own lines are exactly, in this order: it booted, it validated the boot_args
# hand-off, and it panicked once, on purpose, with reason "probe-reached".
#
# usage: expect-probe.sh <serial-log> <caller-name> [<fields-line> [<hand-off>]]
set -euo pipefail

if [[ $# -lt 2 || $# -gt 4 ]]; then
	echo "usage: expect-probe.sh <serial-log> <caller-name> [<fields-line> [<hand-off>]]" >&2
	exit 2
fi
LOG=$1
WHO=$2

# The optional fourth argument names what the kernel had to validate beyond
# boot_args, because the hand-offs differ (Docs/BootArgs.md):
#   tree        the three-node device tree of the arm64 and riscv64 loaders
#               and of the host tests (the default);
#   x86_64-elf  the x86_64 tree and the measured /efi/platform frequencies;
#   x86_64-xnu  the same for a kernel entered the way XNU is, which must also
#               have called the firmware's runtime services through the
#               addresses the loader gave them.
case "${4:-tree}" in
tree)
	handoff="TESTKERNEL dt-ok nodes=0x00000005 props=0x0000000e"
	;;
x86_64-elf)
	handoff="TESTKERNEL dt-ok x86_64
TESTKERNEL platform-ok"
	;;
x86_64-xnu)
	handoff="TESTKERNEL dt-ok x86_64
TESTKERNEL platform-ok
TESTKERNEL runtime-ok"
	;;
x86_64-xnu-kc)
	handoff="TESTKERNEL dt-ok x86_64
TESTKERNEL kc kext-start-ok
TESTKERNEL platform-ok
TESTKERNEL runtime-ok"
	;;
*)
	echo "expect-probe.sh: unknown hand-off ${4}" >&2
	exit 2
	;;
esac

[[ -f "$LOG" ]] || {
	echo "$WHO: serial log $LOG does not exist" >&2
	exit 1
}

# The kernel writes CRLF, and firmware may leave ANSI escapes on the line it
# shares with the first kernel line. Only whole kernel lines count, and the
# BEGIN line's magic and revision fields are dropped.
esc=$'\033'
events=""
while IFS= read -r raw; do
	line=${raw//$'\r'/}
	while [[ $line == *"${esc}["* ]]; do
		head=${line%%"${esc}["*}
		tail=${line#*"${esc}["}
		while [[ -n $tail && ${tail:0:1} != [A-Za-z] ]]; do
			tail=${tail:1}
		done
		line=${head}${tail:1}
	done
	case "$line" in
	TESTKERNEL\ * | PSTR\ * | PANIC\ *) ;;
	*) continue ;;
	esac
	case "$line" in
	"PANIC BEGIN"*) line="PANIC BEGIN" ;;
	"PANIC END"*) line="PANIC END" ;;
	esac
	events+="${events:+$'\n'}${line}"
done <"$LOG"

# The optional third argument is the arch's fields line: kernel.c prints one
# naming what it validated, and the two arches name different fields. A caller
# that does not name one (the host tests) is not held to it.
fields=${3:+TESTKERNEL fields=$3
}

expected="TESTKERNEL boot
TESTKERNEL cmdline
${fields}${handoff}
TESTKERNEL handoff-ok
PANIC BEGIN
PSTR probe-reached
PANIC END"

if [[ "$events" != "$expected" ]]; then
	reasons=""
	while IFS= read -r line; do
		case "$line" in
		"PSTR "*) reasons+="${line#PSTR } " ;;
		esac
	done <<<"$events"
	echo "$WHO: not a passing boot (panic reason: ${reasons:-none})" >&2
	echo "---- expected kernel lines ----" >&2
	echo "$expected" >&2
	echo "---- kernel lines in $LOG ----" >&2
	echo "${events:-<none>}" >&2
	echo "---- full serial log ----" >&2
	cat "$LOG" >&2
	exit 1
fi

# forge test matches this fixed line; the caller and log path vary per run.
echo "$WHO: deliberate probe panic captured in $LOG"
echo "boot probe: hand-off validated"
