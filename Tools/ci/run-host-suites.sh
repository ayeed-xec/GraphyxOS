#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Run every Tests/host/libcc_kext*/, Tests/host/libcommonCrypto/, Tests/host/apfs_core/,
# Tests/host/apfs_crash/, Tests/host/apfs_files/, Tests/host/apfs_tools/,
# Tests/host/apfs_read/,
# Tests/host/apfs_codec/, Tests/host/mkapfs/,
# Tests/host/Security/, Tests/host/libkeymgr_behaviour/, Tests/host/libxpc_activity/, Tests/host/libxpc_behaviour/,
# Tests/host/libxpc_plist/, Tests/host/libxpc_transaction/, Tests/host/launchd/, Tests/host/launchd_bundle/,
# Tests/host/launchd_calendar/, Tests/host/launchd_control/, Tests/host/launchd_exits/, Tests/host/launchd_rules/,
# Tests/host/launchd_shutdown/, Tests/host/launchd_sockets/, Tests/host/launchd_state/,
# Tests/host/launchd_transaction/, Tests/host/launchd_watch/,
# Tests/host/launchctl/, Tests/host/shutdown_cmds/, Tests/host/foundation_decimal/,
# Tests/host/boot_manifest/, Tests/host/fontparser/,
# Tests/host/skylight_*/, Tests/host/appkit_*/, Tests/host/quartzcore_*/,
# Tests/host/corefoundation_standin/ and Tests/host/coregraphics_*/ run.sh suites,
# each in its own build directory, and fail if any suite fails. The last line
# a passing suite printed is repeated here. Used by the corecrypto CI matrix.
#
# A suite that does not run its checks says so, and is counted as a skip, never
# as a pass. The two markers a suite prints, both on stdout or stderr:
#
#   <name>: SKIP: <reason>            the whole suite did not run
#   <name>: PARTIAL SKIP <leg>: <r>   one leg of a suite did not run
#
# A suite may exit 77 after printing a marker; that is not a failure here.
#
# A log that talks about skipping without either marker fails the run: a skip
# nobody can account for is the thing this harness exists to stop.
#
# A suite that runs in full must print the line its test.toml has in `expect`,
# exactly, as `forge test` requires.
#
# Environment:
#   SUITE_SKIP   space-separated exact suite names to leave out (the suites a
#                target cannot build: x86 asm on arm64, cross builds without a
#                cross compiler, ...). Every skipped name is printed.
#   SUITE_ONLY   space-separated exact suite names to run instead of all.
#   LIBCC_REQUIRE_TOOLCHAIN  passed to the suites; 1 turns a missing gcc/gcov
#                or sanitizer runtime into a failure instead of a skip.
#   SUITE_JOBS   how many suites run at the same time (1). Only the suites of
#                SUITE_TOGETHER do: those that build and compute in their own
#                build directory and neither measure time, nor bind a port, nor
#                start every processor themselves. They are started first;
#                every other suite then runs alone, as before. The report is
#                in the order of the list either way, and a suite is judged by
#                the same rules. Needs bash 4.3 (wait -n); an older bash runs
#                one at a time.
#   SUITE_TOGETHER  space-separated names or patterns of those suites.
#
# Writes $out/summary.tsv: <name> TAB <state> TAB <reason>, state one of
# pass, partial, skip, fail.
#
# Bash 3.2 compatible: macOS runs this with /bin/bash.
set -uo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
skip=" ${SUITE_SKIP:-} "
only=" ${SUITE_ONLY:-} "
out=${SUITE_OUT:-"$root/.scratch/ci-suites"}
mkdir -p "$out"
summary="$out/summary.tsv"
: >"$summary"

failed=0
ran=0
skipped=0
partial=0
passed=0
failed_names=""
skip_count=0

record()
{
	printf '%s\t%s\t%s\n' "$1" "$2" "$3" >>"$summary"
}

# stated_verdict <test.toml>: the text of its `expect`, or nothing.
stated_verdict()
{
	local line pattern='^expect[[:space:]]*=[[:space:]]*"(.*)"[[:space:]]*$'

	[ -f "$1" ] || return 0
	while IFS= read -r line || [ -n "$line" ]; do
		if [[ $line =~ $pattern ]]; then
			printf '%s\n' "${BASH_REMATCH[1]}"
			return 0
		fi
	done <"$1"
}

suites=("$root"/Tests/host/libcc_kext*/ "$root"/Tests/host/libcommonCrypto/ \
	"$root"/Tests/host/Security/ \
	"$root"/Tests/host/apfs_core/ \
	"$root"/Tests/host/apfs_crash/ "$root"/Tests/host/apfs_files/ \
	"$root"/Tests/host/apfs_tools/ \
	"$root"/Tests/host/mkapfs/ \
	"$root"/Tests/host/apfs_read/ "$root"/Tests/host/apfs_codec/ \
	"$root"/Tests/host/libkeymgr_behaviour/ "$root"/Tests/host/libxpc_activity/ \
	"$root"/Tests/host/libxpc_behaviour/ \
	"$root"/Tests/host/libxpc_plist/ "$root"/Tests/host/libxpc_transaction/ \
	"$root"/Tests/host/launchd/ \
	"$root"/Tests/host/launchd_bundle/ "$root"/Tests/host/launchd_calendar/ \
	"$root"/Tests/host/launchd_control/ "$root"/Tests/host/launchd_exits/ \
	"$root"/Tests/host/launchd_rules/ "$root"/Tests/host/launchd_shutdown/ \
	"$root"/Tests/host/launchd_sockets/ \
	"$root"/Tests/host/launchd_state/ "$root"/Tests/host/launchd_transaction/ \
	"$root"/Tests/host/launchd_watch/ \
	"$root"/Tests/host/launchctl/ "$root"/Tests/host/shutdown_cmds/ \
	"$root"/Tests/host/boot_manifest/ \
	"$root"/Tests/host/foundation_decimal/ "$root"/Tests/host/fontparser/ \
	"$root"/Tests/host/skylight_*/ "$root"/Tests/host/quartzcore_*/ \
	"$root"/Tests/host/appkit_*/ \
	"$root"/Tests/host/corefoundation_standin/ "$root"/Tests/host/coregraphics_*/)

# wanted NAME SUITE: the suite is there and neither SUITE_ONLY nor SUITE_SKIP leaves it out.
wanted()
{
	[ -f "$2/run.sh" ] || return 1
	if [ "$only" != "  " ]; then
		case "$only" in
		*" $1 "*) ;;
		*) return 1 ;;
		esac
	fi
	case "$skip" in
	*" $1 "*) return 1 ;;
	esac
	return 0
}

# run_suite NAME SUITE: run it into its log; the exit status goes to a file,
# for a suite that runs beside others.
run_suite()
{
	local status=0

	if command -v timeout >/dev/null 2>&1; then
		BUILD_DIR="$out/$1" timeout 2400 bash "$2/run.sh" >"$out/$1.log" 2>&1 || status=$?
	else
		BUILD_DIR="$out/$1" bash "$2/run.sh" >"$out/$1.log" 2>&1 || status=$?
	fi
	echo "$status" >"$states/$1.new"
	mv "$states/$1.new" "$states/$1"
}

# together NAME: the suite may run beside others.
together()
{
	local pattern

	case $1 in
	libcc_kext_bench) return 1 ;; # it measures time
	esac
	for pattern in ${SUITE_TOGETHER-libcc_kext libcc_kext_* libcommonCrypto apfs_codec apfs_core apfs_read apfs_tools mkapfs libkeymgr_behaviour foundation_decimal}; do
		# shellcheck disable=SC2254 # a pattern is meant
		case $1 in
		$pattern) return 0 ;;
		esac
	done
	return 1
}

# The exit statuses of this run, apart from those of an earlier run into the same folder.
states=$(mktemp -d "$out/status.XXXXXX") || exit 1
jobs=${SUITE_JOBS:-1}
if [ "${BASH_VERSINFO[0]}" -lt 4 ] || { [ "${BASH_VERSINFO[0]}" -eq 4 ] && [ "${BASH_VERSINFO[1]}" -lt 3 ]; }; then
	jobs=1
fi
beside=0
if [ "$jobs" -gt 1 ]; then
	running=0
	for suite in "${suites[@]}"; do
		name=$(basename "$suite")
		wanted "$name" "$suite" || continue
		together "$name" || continue
		if [ "$running" -ge "$jobs" ]; then
			wait -n || true
			running=$((running - 1))
		fi
		run_suite "$name" "$suite" &
		running=$((running + 1))
		beside=$((beside + 1))
	done
	wait
	echo "run-host-suites: $beside suites ran $jobs at a time; the others run alone"
fi

for suite in "${suites[@]}"; do
	name=$(basename "$suite")
	[ -f "$suite/run.sh" ] || continue
	if [ "$only" != "  " ]; then
		case "$only" in
		*" $name "*) ;;
		*) continue ;;
		esac
	fi
	case "$skip" in
	*" $name "*)
		echo "run-host-suites: skip $name (not buildable on this target)"
		skipped=$((skipped + 1))
		skip_count=$((skip_count + 1))
		record "$name" skip "left out by SUITE_SKIP"
		continue
		;;
	esac
	ran=$((ran + 1))
	echo "run-host-suites: $name"
	log="$out/$name.log"
	# A suite that ran beside others left its status; any other runs now.
	[ -f "$states/$name" ] || run_suite "$name" "$suite"
	status=$(<"$states/$name")
	# 77 is a suite saying a leg could not run here (forge test counts it as a
	# skip); its marker below decides whether that was partial or whole.
	said_skip=0
	if [ "$status" -eq 77 ]; then
		said_skip=1
		status=0
	fi
	if [ "$status" -ne 0 ]; then
		echo "run-host-suites: $name FAILED (exit $status), tail of $log:" >&2
		tail -20 "$log" >&2
		failed=$((failed + 1))
		failed_names="$failed_names $name"
		record "$name" fail "exit $status"
		continue
	fi

	whole=$(grep -E "^${name}: SKIP(:| )" "$log" 2>/dev/null)
	legs=$(grep -E "^${name}: PARTIAL SKIP(:| )" "$log" 2>/dev/null)
	if [ -n "$whole" ]; then
		skipped=$((skipped + 1))
		skip_count=$((skip_count + 1))
		reason=${whole#"$name": SKIP: }
		reason=${reason//$'\n'/;}
		echo "run-host-suites: SKIP $name: $reason"
		record "$name" skip "$reason"
		continue
	fi
	# No marker, but the log talks about skipping: refuse to call that a pass.
	# Marker lines and a plain "<n> skipped" count on a verdict line are the
	# accounted forms; anything else is a skip nobody wrote down.
	residual=$(grep -i 'skip' "$log" 2>/dev/null |
		grep -vE "^${name}: (PARTIAL )?SKIP(:| )" |
		grep -vE '[0-9]+ skipped')
	if [ -n "$residual" ]; then
		echo "run-host-suites: $name FAILED: its log mentions a skip without a '${name}: SKIP:' or 'PARTIAL SKIP' marker:" >&2
		printf '%s\n' "$residual" >&2
		failed=$((failed + 1))
		failed_names="$failed_names $name"
		record "$name" fail "unlabelled skip text"
		continue
	fi
	if [ -n "$legs" ]; then
		partial=$((partial + 1))
		reason=${legs#"$name": PARTIAL SKIP }
		reason=${reason//$'\n'/;}
		echo "run-host-suites: PARTIAL $name: $reason"
		record "$name" partial "$reason"
		continue
	fi
	if [ "$said_skip" -eq 1 ]; then
		echo "run-host-suites: $name FAILED: it exited 77 (skip) without a SKIP or PARTIAL SKIP marker" >&2
		failed=$((failed + 1))
		failed_names="$failed_names $name"
		record "$name" fail "exit 77 without a marker"
		continue
	fi
	# The verdict line test.toml states, as forge test requires it: a suite that
	# runs fewer cases, or more, than it says is not a pass.
	expect=$(stated_verdict "$suite/test.toml")
	if [ -n "$expect" ] && ! grep -qxF -- "$expect" "$log"; then
		echo "run-host-suites: $name FAILED: no output line is \"$expect\", the last is:" >&2
		tail -n 1 "$log" >&2
		failed=$((failed + 1))
		failed_names="$failed_names $name"
		record "$name" fail "expected verdict line missing"
		continue
	fi
	passed=$((passed + 1))
	echo "run-host-suites: PASS $name: $(tail -n 1 "$log")"
	record "$name" pass ""
done

if [ "$failed" -ne 0 ]; then
	echo "run-host-suites: $failed of $ran suites failed:$failed_names" >&2
	echo "run-host-suites: $passed passed, $skipped skipped, $partial with partial skips, $failed failed" >&2
	exit 1
fi
echo "run-host-suites: $passed passed, $skipped skipped, $partial with partial skips, 0 failed ($ran run)"
