#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Run the boot tests of one group of Tests/boot/ci-groups.txt, in the order of
# that file, and stop at the first that fails (ADR-872). Each test is announced
# with the time, so a log says how long each took.
#
#   Tools/ci/boot-group.sh <group>          run the group
#   Tools/ci/boot-group.sh --list [group]   print the commands, and run nothing
#
# When a test fails, each serial log it wrote is shown: the logs are gone with
# the machine that ran the job. Shown are the first kernel panic, from a few
# lines before it through its registers and backtrace, and the last lines of the
# console, where a kernel or a process 1 says why it stopped. A panic that says
# "initproc failed to start" is the expected end of a boot without a process 1
# and is not looked for. Where a test wrote serial.log and a cleaned serial.txt
# beside it, the text is shown once, from serial.txt. A test that shows its own
# log (show_log, and Tests/boot/smoke-userland.sh) is left to do so.
#
# With BOOT_KEEP_DIR set, the serial logs of the failed test are also copied
# into that folder, which must not exist yet, for the job to upload; a log above
# BOOT_KEEP_BYTES (8 MiB) is kept as its first and its last half of that size.
# The pictures of a screen that never became right, which a display test leaves
# as <shot>.wrong.ppm, are copied there too and not printed: the newest
# BOOT_KEEP_PICTURES (4) of them, and none above 16 MiB.
#
# BOOT_GROUPS names another list, for tests. BOOT_LOG_LINES is how many last
# lines of a log are shown (40), BOOT_PANIC_BEFORE how many lines before the
# panic (10), and BOOT_PANIC_LINES how many from the panic on (150).
set -euo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
list=${BOOT_GROUPS:-$root/Tests/boot/ci-groups.txt}
usage="usage: boot-group.sh <group> | --list [group]"

run=1
if [ "${1:-}" = --list ]; then
	run=0
	shift
fi
group=${1:-}
if [ "$run" -eq 1 ] && { [ -z "$group" ] || [ "$group" = none ]; }; then
	echo "$usage" >&2
	exit 2
fi

# new_logs MARK: the serial logs newer than the file MARK, each text once.
new_logs() {
	local base=${BOOT_BUILD_DIR:-$root/build} log
	[ -d "$base" ] || return 0
	while IFS= read -r log; do
		case $log in
		*.log) [ ! "${log%.log}.txt" -nt "$1" ] || continue ;;
		esac
		printf '%s\n' "$log"
	done < <(find "$base" -type f -name 'serial*' -newer "$1" 2>/dev/null | LC_ALL=C sort)
}

# show_log LOG: the first panic of LOG and its last lines, no line twice.
show_log() {
	local log=$1 tail_lines=${BOOT_LOG_LINES:-40} text total first from to rest
	text=$(mktemp "$marks/text.XXXXXX")
	tr -d '\r\000' <"$log" >"$text"
	total=$(wc -l <"$text")
	total=$((total + 0))
	rest=$((total - tail_lines + 1))
	[ "$rest" -ge 1 ] || rest=1
	first=$(grep -an 'panic(' "$text" | grep -av 'initproc failed to start' | head -n 1 | cut -d: -f1 || true)
	if [ -n "$first" ]; then
		from=$((first - ${BOOT_PANIC_BEFORE:-10}))
		[ "$from" -ge 1 ] || from=1
		to=$((first + ${BOOT_PANIC_LINES:-150} - 1))
		if [ "$to" -ge $((rest - 1)) ]; then
			# The panic reaches the last lines: one piece.
			rest=$from
		else
			printf '\n---- the first panic of %s, lines %d to %d of %d\n' "$log" "$from" "$to" "$total"
			head -n "$to" "$text" | tail -n "+$from"
			printf -- '---- %d lines left out\n' "$((rest - to - 1))"
		fi
	fi
	printf '\n---- %s, lines %d to %d of %d\n' "$log" "$rest" "$total" "$total"
	tail -n "+$rest" "$text"
	printf '\n---- end of %s\n' "$log"
}

# keep_logs MARK: copy the serial logs newer than MARK into BOOT_KEEP_DIR.
keep_logs() {
	local base=${BOOT_BUILD_DIR:-$root/build} max=${BOOT_KEEP_BYTES:-8388608} log name bytes kept=0
	[ -n "${BOOT_KEEP_DIR:-}" ] || return 0
	mkdir -p "$(dirname "$BOOT_KEEP_DIR")"
	mkdir "$BOOT_KEEP_DIR"
	while IFS= read -r log; do
		name=${log#"$base"/}
		name=${name//\//__}
		bytes=$(wc -c <"$log")
		if [ "$bytes" -le "$max" ]; then
			cp "$log" "$BOOT_KEEP_DIR/$name"
		else
			{
				head -c $((max / 2)) "$log"
				printf '\n---- boot-group: %d bytes left out here\n' $((bytes - max / 2 * 2))
				tail -c $((max / 2)) "$log"
			} >"$BOOT_KEEP_DIR/$name"
		fi
		kept=$((kept + 1))
	done < <(new_logs "$1")
	echo "boot-group: $kept serial logs kept in $BOOT_KEEP_DIR"
	kept=0
	while IFS= read -r log; do
		[ "$kept" -lt "${BOOT_KEEP_PICTURES:-4}" ] || {
			echo "boot-group: more pictures than ${BOOT_KEEP_PICTURES:-4}; the older ones are not kept"
			break
		}
		bytes=$(wc -c <"$log")
		if [ "$bytes" -gt 16777216 ]; then
			echo "boot-group: $log has $bytes bytes and is not kept"
			continue
		fi
		name=${log#"$base"/}
		cp "$log" "$BOOT_KEEP_DIR/${name//\//__}"
		kept=$((kept + 1))
	done < <([ ! -d "$base" ] || find "$base" -type f -name '*.wrong.ppm' -newer "$1" -printf '%T@ %p\n' 2>/dev/null |
		LC_ALL=C sort -rn | cut -d' ' -f2-)
	[ "$kept" -eq 0 ] || echo "boot-group: $kept pictures of a wrong screen kept in $BOOT_KEEP_DIR"
}

# serial_logs MARK SCRIPT: show the serial logs newer than the file MARK.
serial_logs() {
	local mark=$1 script=$2 log shown=0
	case $script in
	*/smoke-userland.sh) return 0 ;;
	esac
	if [ -f "$script" ] && grep -q 'show_log' "$script"; then
		return 0
	fi
	while IFS= read -r log; do
		shown=$((shown + 1))
		show_log "$log"
	done < <(new_logs "$mark")
	[ "$shown" -ne 0 ] || echo "boot-group: the test wrote no serial log under ${BOOT_BUILD_DIR:-$root/build}"
}

cd "$root"
marks=$(mktemp -d "${TMPDIR:-/tmp}/boot-group.XXXXXX")
count=0
while IFS= read -r line || [ -n "$line" ]; do
	[[ $line =~ ^[[:space:]]*(#.*)?$ ]] && continue
	read -r -a words <<<"$line"
	if [ "${#words[@]}" -lt 2 ]; then
		echo "error: $list: not a '<group> <command>' line: $line" >&2
		exit 1
	fi
	[ -z "$group" ] || [ "${words[0]}" = "$group" ] || continue
	count=$((count + 1))
	if [ "$run" -eq 0 ]; then
		if [ -n "$group" ]; then
			printf '%s\n' "${words[*]:1}"
		else
			printf '%s\n' "${words[*]}"
		fi
		continue
	fi
	printf '\n== boot %s: %s (%s)\n' "$group" "${words[*]:1}" "$(date -u +%H:%M:%S)"
	script=''
	for word in "${words[@]:1}"; do
		[[ $word =~ ^[A-Za-z_][A-Za-z0-9_]*= ]] && continue
		script=$word
		break
	done
	: >"$marks/$count"
	status=0
	# The stdin of a test is not the list.
	env "${words[@]:1}" </dev/null || status=$?
	if [ "$status" -ne 0 ]; then
		echo "boot-group: ${words[*]:1} exited $status" >&2
		serial_logs "$marks/$count" "$script" >&2
		keep_logs "$marks/$count" >&2
		exit "$status"
	fi
done <"$list"

if [ "$count" -eq 0 ] && [ -n "$group" ]; then
	echo "error: $list has no test in group '$group'" >&2
	exit 1
fi
if [ "$run" -eq 1 ]; then
	printf '\nboot group %s: %d tests passed (%s)\n' "$group" "$count" "$(date -u +%H:%M:%S)"
fi
