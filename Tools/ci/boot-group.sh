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
# When a test fails, the end of each serial log it wrote is printed: the logs are
# gone with the machine that ran the job, and the last lines of the console are
# where a kernel or a process 1 says why it stopped. A test that shows its own
# log (show_log, and Tests/boot/smoke-userland.sh) is left to do so.
#
# BOOT_GROUPS names another list, for tests. BOOT_LOG_LINES is how many lines
# of a log are shown (40).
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

# serial_logs MARK SCRIPT: the end of each serial log newer than the file MARK.
serial_logs() {
	local mark=$1 script=$2 base=${BOOT_BUILD_DIR:-$root/build} log shown=0
	case $script in
	*/smoke-userland.sh) return 0 ;;
	esac
	if [ -f "$script" ] && grep -q 'show_log' "$script"; then
		return 0
	fi
	[ -d "$base" ] || return 0
	while IFS= read -r log; do
		shown=$((shown + 1))
		printf '\n---- the last %s lines of %s\n' "${BOOT_LOG_LINES:-40}" "$log"
		tail -n "${BOOT_LOG_LINES:-40}" "$log" | tr -d '\r\000'
		printf '\n---- end of %s\n' "$log"
	done < <(find "$base" -type f -name 'serial*' -newer "$mark" 2>/dev/null | LC_ALL=C sort)
	[ "$shown" -ne 0 ] || echo "boot-group: the test wrote no serial log under $base"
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
