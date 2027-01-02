#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/boot-group.sh shows, when a boot test fails, what the serial logs
# say, and the logs are gone with the machine afterwards. So what it shows must
# hold the reason: with made-up tests that write long logs, the first panic must
# be shown with the lines before it and its backtrace, a log with many panics
# must stay short, the expected end of a boot without a process 1 must not be
# taken for a panic, a text must be shown once, and the whole logs must be kept
# where the job uploads them.
#
#   bash Tests/gates/boot-group-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/boot-group-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

passed=0
failed=0
ok() {
	passed=$((passed + 1))
	echo "ok: $*"
}
bad() {
	failed=$((failed + 1))
	echo "FAIL: $*" >&2
}
# has FILE TEXT NAME / hasnt FILE TEXT NAME: a fixed text is, or is not, in FILE.
has() {
	if grep -qF -- "$2" "$1"; then ok "$3"; else bad "$3: '$2' is not in $1"; fi
}
hasnt() {
	if grep -qF -- "$2" "$1"; then bad "$3: '$2' is in $1"; else ok "$3"; fi
}
# check NAME COMMAND...: the command succeeds.
check() {
	local name=$1
	shift
	if "$@"; then ok "$name"; else bad "$name"; fi
}
# count FILE TEXT N NAME: TEXT is on exactly N lines of FILE.
count() {
	local n
	n=$(grep -cF -- "$2" "$1" || true)
	if [ "$n" -eq "$3" ]; then ok "$4"; else bad "$4: '$2' on $n lines of $1, not $3"; fi
}

# A made-up test: it writes the log its first word names and fails.
mkdir "$work/tests"
cat >"$work/tests/writer.sh" <<'WRITER'
#!/usr/bin/env bash
# writer.sh <kind> <status>: write a serial log of that kind, exit with status.
set -euo pipefail
out=$BOOT_BUILD_DIR/$1
mkdir -p "$out"
lines() { # lines <first> <last> <word>
	local i
	for ((i = $1; i <= $2; i++)); do printf '%s line %d\r\n' "$3" "$i"; done
}
case $1 in
early)
	# A panic early, then a long report: the reason is far from the end.
	{
		lines 1 300 boot
		printf 'the reason is on this line\r\n'
		printf 'panic(cpu 0 caller 0xfeed): "made up" @file.c:1\r\n'
		printf 'Backtrace (CPU 0), frame 0xaa : return 0xbb\r\n'
		lines 1 400 report
		printf 'the very last line\r\n'
	} >"$out/serial.log"
	tr -d '\r\000' <"$out/serial.log" >"$out/serial.txt"
	;;
many)
	{
		lines 1 50 boot
		for n in 1 2 3 4 5 6 7 8; do
			printf 'panic(cpu %d caller 0x1): "number %d"\r\n' "$n" "$n"
			lines 1 300 "dump$n"
		done
	} >"$out/serial.log"
	;;
late)
	{
		lines 1 100 boot
		printf 'panic(cpu 0 caller 0x2): "near the end"\r\n'
		lines 1 5 tail
	} >"$out/serial.log"
	;;
noinit)
	{
		lines 1 200 boot
		printf 'panic(cpu 0 caller 0x3): "initproc failed to start -- exit reason"\r\n'
		lines 1 100 after
	} >"$out/serial.log"
	;;
large)
	{
		printf 'the first line of a large log\n'
		lines 1 20000 filler
		printf 'the last line of a large log\n'
	} >"$out/serial.log"
	;;
shows)
	lines 1 10 own >"$out/serial.log"
	;;
pictures)
	lines 1 10 screen >"$out/serial.log"
	for n in 1 2 3 4 5 6; do
		printf 'P6 picture %d\n' "$n" >"$out/look-$n.wrong.ppm"
		printf 'P6 right\n' >"$out/look-$n.ppm"
		sleep 0.05
	done
	;;
esac
exit "$2"
WRITER
: >"$work/list"
# The same under another name, with the word that says it prints its own log.
{
	cat "$work/tests/writer.sh"
	echo '# show_log'
} >"$work/tests/own.sh"
chmod +x "$work/tests/writer.sh" "$work/tests/own.sh"
for kind in early many late noinit large pictures; do
	echo "$kind $work/tests/writer.sh $kind 7" >>"$work/list"
done
echo "shows $work/tests/own.sh shows 7" >>"$work/list"
echo "fine $work/tests/writer.sh late 0" >>"$work/list"

# group NAME [VAR=value...]: run the group NAME with its own build folder.
group() {
	local name=$1
	shift
	status=0
	env BOOT_GROUPS="$work/list" BOOT_BUILD_DIR="$work/build-$name" \
		BOOT_KEEP_DIR="$work/keep-$name" "$@" \
		bash "$root/Tools/ci/boot-group.sh" "$name" >"$work/$name.out" 2>&1 || status=$?
}

group early
out=$work/early.out
check "the status of the failed test is the status of the group" [ "$status" -eq 7 ]
has "$out" 'the reason is on this line' "the line before the panic is shown"
has "$out" 'panic(cpu 0 caller 0xfeed): "made up" @file.c:1' "the panic line is shown"
has "$out" 'Backtrace (CPU 0), frame 0xaa : return 0xbb' "the backtrace is shown"
has "$out" 'boot line 292' "ten lines before the panic are shown"
hasnt "$out" 'boot line 291' "and no more than ten"
has "$out" 'report line 148' "150 lines from the panic on are shown"
hasnt "$out" 'report line 149' "and no more than 150"
has "$out" 'the very last line' "the last lines are shown as before"
has "$out" 'report line 362' "the last 40 lines are shown"
hasnt "$out" 'report line 361' "and no more than 40"
has "$out" 'lines left out' "what is left out is counted"
count "$out" 'the very last line' 1 "serial.log and serial.txt are shown once"
has "$out" 'early/serial.txt' "the cleaned text is the one shown"
hasnt "$out" 'early/serial.log' "and the raw log is not"
if grep -q $'\r' "$out"; then bad "a carriage return is in what is shown"; else ok "no carriage return is shown"; fi
check "the cleaned log is kept for the job to upload" [ -f "$work/keep-early/early__serial.txt" ]
check "the same text is kept once" [ ! -e "$work/keep-early/early__serial.log" ]
check "the kept log is the whole log" cmp -s "$work/build-early/early/serial.txt" "$work/keep-early/early__serial.txt"

group many
out=$work/many.out
has "$out" '"number 1"' "the first of many panics is shown"
hasnt "$out" '"number 2"' "the second is not: its lines are past the limit"
n=$(wc -l <"$out")
check "a log with eight panics gives $n lines, under 230" [ "$n" -lt 230 ]
has "$out" 'dump8 line 300' "and its last lines"

group late
out=$work/late.out
count "$out" '"near the end"' 1 "a panic within the last lines is shown once"
has "$out" 'boot line 91' "with the lines before it"
hasnt "$out" 'lines left out' "in one piece"

group noinit
out=$work/noinit.out
hasnt "$out" 'the first panic of' "initproc failed to start is not taken for a panic"
has "$out" 'after line 100' "its last lines are shown"
hasnt "$out" 'boot line 200' "and nothing from before"

group large BOOT_KEEP_BYTES=4096
kept=$work/keep-large/large__serial.log
bytes=$(wc -c <"$kept" 2>/dev/null || echo 0)
check "a large log is kept cut to the limit ($bytes bytes)" test "$bytes" -gt 4096 -a "$bytes" -lt 4300
has "$kept" 'the first line of a large log' "with its start"
has "$kept" 'the last line of a large log' "and its end"
has "$kept" 'bytes left out here' "and a line that says what is missing"

group shows
out=$work/shows.out
hasnt "$out" 'own line' "a test that shows its own log is left to do so"
check "but its log is kept all the same" [ -f "$work/keep-shows/shows__serial.log" ]

group pictures
out=$work/pictures.out
n=$(find "$work/keep-pictures" -name '*.wrong.ppm' | wc -l)
check "the newest four pictures of a wrong screen are kept, not all six" [ "$n" -eq 4 ]
check "the newest is among them" [ -f "$work/keep-pictures/pictures__look-6.wrong.ppm" ]
check "the oldest is not" [ ! -e "$work/keep-pictures/pictures__look-1.wrong.ppm" ]
check "a picture of a right screen is not kept" [ ! -e "$work/keep-pictures/pictures__look-6.ppm" ]
has "$out" 'more pictures than 4' "that some were left is said"
hasnt "$out" 'P6 picture' "a picture is not printed"
group pictures BOOT_KEEP_PICTURES=0 BOOT_KEEP_DIR="$work/keep-no-pictures"
check "with a limit of none the logs are still kept" [ -f "$work/keep-no-pictures/pictures__serial.log" ]
n=$(find "$work/keep-no-pictures" -name '*.wrong.ppm' | wc -l)
check "with a limit of none, none is kept" [ "$n" -eq 0 ]

group fine
check "a group that passes exits 0" [ "$status" -eq 0 ]
check "and keeps nothing" [ ! -e "$work/keep-fine" ]

# Nothing of the environment of the job is in what is shown or kept.
group early SECRET_LIKE_VALUE=do-not-print-me-4711 BOOT_KEEP_DIR="$work/keep-early-again"
check "the logs of that run are kept" [ -f "$work/keep-early-again/early__serial.txt" ]
if grep -rqF 'do-not-print-me-4711' "$work/early.out" "$work/keep-early-again" 2>/dev/null; then
	bad "a value of the environment is in the output or in the kept logs"
else
	ok "no value of the environment is shown or kept"
fi

echo "boot-group-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
