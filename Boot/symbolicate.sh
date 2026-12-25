#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

# Writes only into the directory build.sh made (AGENTS.md); noclobber (-C)
# makes any redirect onto an existing file fail instead of truncating it.
set -C
BUILD=${BOOT_BUILD_DIR:?set BOOT_BUILD_DIR to the directory build.sh printed}
LOG="$BUILD/serial.log"
ELF=""
OUT=""
EXPECT=""

while [[ $# -gt 0 ]]; do
	case "$1" in
	--log)
		LOG="$2"
		shift 2
		;;
	--elf)
		ELF="$2"
		shift 2
		;;
	--out)
		OUT="$2"
		shift 2
		;;
	--expect-frames)
		EXPECT="$2"
		shift 2
		;;
	*)
		echo "symbolicate.sh: unknown option $1" >&2
		exit 2
		;;
	esac
done

[[ -f "$LOG" ]]
if [[ -z "$ELF" ]]; then
	for candidate in "$BUILD/testkernel.elf" "$BUILD/kernel.elf"; do
		if [[ -f "$candidate" ]]; then
			ELF="$candidate"
			break
		fi
	done
fi
[[ -n "$ELF" && -f "$ELF" ]]

# Named after the log (or --out), so runs that share one BOOT_BUILD_DIR do not
# collide.
SYMBOLS="${LOG%.log}-symbols.sorted"
SYMBOLICATED=${OUT:-${LOG%.log}-symbolicated.txt}

SYMBOLIZER=""
if command -v llvm-symbolizer >/dev/null 2>&1; then
	SYMBOLIZER=$(command -v llvm-symbolizer)
fi

llvm-nm -n "$ELF" | while read -r addr type name; do
	case "$type" in
	[tTdrRbB]) ;;
	*) continue ;;
	esac
	[[ -n $name && $name != .L* ]] || continue
	printf '%s %s\n' "$addr" "$name"
done | sort -u >"$SYMBOLS"

# Every FRAME is a return address: the instruction after a call. When the
# call is a function's last instruction (arm64 and riscv64 tail position),
# that address is already the next function's first byte, so the frame is
# looked up at addr - 1, inside the call, and printed as an offset from the
# calling function.
symbolicate() {
	local addr=$1
	local dec=$((16#${addr#0x} - 1))
	local line=""
	local symaddr sym
	while read -r symaddr sym; do
		local a=$((16#${symaddr#0x}))
		[[ $a -le $dec ]] || break
		line="$sym $a"
	done <"$SYMBOLS"
	local base
	sym=${line%% *}
	base=${line##* }
	if [[ -z "$sym" ]]; then
		echo "?+$addr"
		return
	fi
	local off=$((dec + 1 - base))
	if [[ $off -eq 0 ]]; then
		echo "$sym"
	else
		echo "$sym+0x$(printf %x "$off")"
	fi
}

: > "$SYMBOLICATED"
names=()

while IFS= read -r line; do
	line=${line%$'\r'}
	case "$line" in
	PSTR\ *)
		echo "reason: ${line#PSTR }" | tee -a "$SYMBOLICATED"
		;;
	FRAME\ *)
		addr=${line#FRAME }
		frame=$(symbolicate "$addr")
		names+=("${frame%%+*}")
		if [[ -n "$SYMBOLIZER" ]]; then
			loc=$("$SYMBOLIZER" --obj="$ELF" "$(printf '0x%x' $((16#${addr#0x} - 1)))" | head -1)
			echo "frame: $addr $frame ($loc)" | tee -a "$SYMBOLICATED"
		else
			echo "frame: $addr $frame" | tee -a "$SYMBOLICATED"
		fi
		;;
	esac
done < "$LOG"

if [[ -n "$EXPECT" && "${names[*]}" != "$EXPECT" ]]; then
	echo "symbolicate.sh: frames are '${names[*]}', expected '$EXPECT'" >&2
	exit 1
fi
exit 0
