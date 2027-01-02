#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/fuzz-run.sh counts the fuzz hours that a merge waits for, and stands
# between what a fuzzer prints and a public log; Tools/ci/fuzz-plan.sh decides
# which targets run (ADR-881). This runs both with stand-ins for the fuzz
# programs: the hours and executions of a run and their sums, the sum starting
# anew when the target's line changes while the corpus stays, the processes of
# one, two and five entries, a finding that must reach neither the log, the
# summary nor the kept corpus, the replay of kept inputs, the sealing for a
# certificate, and the list's faults.
#
#   bash Tests/gates/fuzz-run-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/fuzz-run-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

passed=0
failed=0
# check NAME COMMAND...: the command must succeed.
check() {
	local name=$1
	shift
	if "$@"; then
		passed=$((passed + 1))
		echo "ok: $name"
	else
		failed=$((failed + 1))
		echo "FAIL: $name" >&2
	fi
}
has() { grep -qF -- "$2" "$1"; }
hasnt() { ! grep -qF -- "$2" "$1"; }
# clean FILE...: nothing of a finding is in them.
clean() {
	local file
	for file in "$@"; do
		hasnt "$file" SECRET-STACK && hasnt "$file" BAD-INPUT && hasnt "$file" crash-abc || return 1
	done
}

# The stand-in for a libFuzzer program. It adds one input to the corpus and
# says it ran 1000 inputs; what it prints holds a word that must stay out of
# the log. Beside a file <program>.fails it writes a failing input and ends
# with a status that is not 0, and given an input that holds BAD it fails.
# shellcheck disable=SC2016 # the stand-in's own variables
printf '%s\n' '#!/usr/bin/env bash' \
	'prefix="" merge=0 dirs=() inputs=()' \
	'for a in "$@"; do case $a in' \
	'  -artifact_prefix=*) prefix=${a#*=} ;;' \
	'  -merge=1) merge=1 ;;' \
	'  -*) ;;' \
	'  *) if [ -d "$a" ]; then dirs+=("$a"); else inputs+=("$a"); fi ;;' \
	'esac; done' \
	'echo "SECRET-STACK frame 0 in reader" >&2' \
	'if [ -f "$0.needs" ] && [ "${NEEDED:-}" != yes ]; then exit 9; fi' \
	'if [ "$merge" = 1 ]; then for d in "${dirs[@]:1}"; do cp -n "$d"/* "${dirs[0]}"/ 2>/dev/null; done; exit 0; fi' \
	'if [ "${#inputs[@]}" -ne 0 ]; then' \
	'  if [ -f "$0.fixed" ]; then exit 0; fi' \
	'  grep -q BAD "${inputs[0]}" && exit 1; exit 0; fi' \
	'echo "unit $$" >"${dirs[0]}/unit-$$"' \
	'echo "stat::number_of_executed_units: 1000"' \
	'if [ -f "$0.fails" ]; then echo BAD-INPUT >"${prefix}crash-abc"; exit 77; fi' \
	'exit 0' >"$work/standin"
chmod +x "$work/standin" || exit 1

# The sources of the made-up targets are files the tree has and no test changes.
cat >"$work/list" <<EOF
# a made-up list
one   one              NOTICE  cp "$work/standin" "\$FUZZ_OUT/one"
two   a,b              NOTICE  cp "$work/standin" "\$FUZZ_OUT/a"; cp "$work/standin" "\$FUZZ_OUT/b"
five  a,b,c,d,e        NOTICE  for e in a b c d e; do cp "$work/standin" "\$FUZZ_OUT/\$e"; done
bad   bad              NOTICE  cp "$work/standin" "\$FUZZ_OUT/bad"; : >"\$FUZZ_OUT/bad.fails"
none  none             NOTICE  true
broke broke            NOTICE  echo "the compiler said no"; exit 1
env   env              NOTICE  cp "$work/standin" "\$FUZZ_OUT/env"; : >"\$FUZZ_OUT/env.needs"; echo NEEDED=yes >"\$FUZZ_OUT/env.env"
EOF

runs=0
# fuzz ROOT TARGET [VAR=VALUE...]: status in $status, the log in $log, the summary in $summary.
fuzz() {
	local at=$1 target=$2
	shift 2
	runs=$((runs + 1))
	log=$work/log.$runs
	summary=$work/summary.$runs
	status=0
	env FUZZ_LIST="$work/list" FUZZ_ROOT="$work/$at" FUZZ_FOUND="$work/found" FUZZ_SECONDS=1 \
		FUZZ_RUN="run$runs" FUZZ_CERT="$work/no-cert" GITHUB_STEP_SUMMARY="$summary" \
		GITHUB_OUTPUT="$work/output.$runs" "$@" \
		bash "$root/Tools/ci/fuzz-run.sh" "$target" >"$log" 2>&1 || status=$?
}

fuzz r1 one
check "a run without a finding passes" [ "$status" -eq 0 ]
check "one entry gets the four processes" has "$log" "entry=one hash="
check "and their executions are added" has "$log" "processes=4 run_hours=0.00 run_executions=4000 total_hours=0.00 total_executions=4000 runs=1"
check "what the programs print is not in the log" clean "$log" "$summary"
check "the summary has the row" has "$summary" "| one | 4 | 0.00 | 4000 | 0.00 | 4000 | 1 |"
check "it says whether the processes shared processors" has "$log" "processes-shared-processors="
check "the hours are written beside the corpus" [ -s "$work/r1/one/save/hours.tsv" ]
n=$(find "$work/r1/one/save/one" -name 'unit-*' | wc -l)
check "the corpus to keep has what the four processes found" [ "$n" -eq 4 ]

# A later run: the cache gives back what the first one saved.
mkdir -p "$work/r2/one" && cp -R "$work/r1/one/save" "$work/r2/one/save"
fuzz r2 one
check "the second run adds to the first" has "$log" "run_executions=4000 total_hours=0.00 total_executions=8000 runs=2"
n=$(find "$work/r2/one/save/one" -name 'unit-*' | wc -l)
check "the corpus grows" [ "$n" -eq 8 ]

# The line of the target changes: another hash.
mkdir -p "$work/r3/one" && cp -R "$work/r2/one/save" "$work/r3/one/save"
# shellcheck disable=SC2016 # the list holds the words as they are
printf 'one one NOTICE cp "%s" "$FUZZ_OUT/one"; true\n' "$work/standin" >"$work/list.changed"
fuzz r3 one FUZZ_LIST="$work/list.changed"
check "a changed target starts its sum anew" has "$log" "total_executions=4000 runs=1"
n=$(find "$work/r3/one/save/one" -name 'unit-*' | wc -l)
check "and keeps the corpus" [ "$n" -eq 12 ]
n=$(wc -l <"$work/r3/one/save/hours.tsv")
check "the earlier rows stay in the file" [ "$n" -eq 3 ]

fuzz r4 two
check "two entries get two processes each" has "$log" "entry=b hash="
check "with their executions" has "$log" "processes=2 run_hours=0.00 run_executions=2000"
fuzz r5 five
check "five entries get one process each, all of them run" has "$log" "entry=e hash="
n=$(grep -c "processes=1 run_hours=0.00 run_executions=1000" "$log")
check "each of the five ran once" [ "$n" -eq 5 ]

fuzz r6 bad
check "a finding fails the run" [ "$status" -eq 1 ]
check "the log says that the target needs a look" has "$log" "::error::fuzz target bad needs a look"
check "and nothing of the finding" clean "$log" "$summary"
check "the input is kept apart" [ -f "$work/found/bad/run$runs/bad/crash-abc" ]
check "with what the program printed" has "$work/found/bad/run$runs/logs/bad.1.log" SECRET-STACK
check "the corpus to keep holds no failing input" [ -z "$(grep -rl BAD-INPUT "$work/r6/bad/save")" ]
check "the hours of that run are counted all the same" has "$log" "run_executions=4000"
check "the workflow is told to keep the inputs" has "$work/output.$runs" "found=true"
check "no finding is sealed without a certificate" [ ! -e "$work/fuzz-sealed" ]

fuzz r7 bad FUZZ_REPLAY=1
check "a replay fails while a kept input fails" [ "$status" -eq 1 ]
check "and counts it" has "$log" "fuzz-replay: target=bad kept=1 still-failing=1"
check "without a word of it" clean "$log"
# shellcheck disable=SC2016 # the list holds the words as they are
printf 'bad bad NOTICE cp "%s" "$FUZZ_OUT/bad"; : >"$FUZZ_OUT/bad.fixed"\n' "$work/standin" >"$work/list.fixed"
fuzz r8 bad FUZZ_REPLAY=1 FUZZ_LIST="$work/list.fixed"
check "a replay passes when the reader is repaired" [ "$status" -eq 0 ]
check "and says so" has "$log" "fuzz-replay: target=bad kept=1 still-failing=0"
fuzz r9 one FUZZ_REPLAY=1
check "a replay with nothing kept passes" has "$log" "fuzz-replay: target=one kept=0 still-failing=0"

if command -v openssl >/dev/null 2>&1 &&
	openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=test -keyout "$work/key.pem" \
		-out "$work/cert.pem" >/dev/null 2>&1; then
	mkdir "$work/sealed-root"
	fuzz sealed-root/fuzz bad FUZZ_CERT="$work/cert.pem"
	sealed=$work/sealed-root/fuzz-sealed/bad-run$runs.cms
	check "with a certificate the finding is sealed" [ -s "$sealed" ]
	check "the sealed file shows nothing of it" clean "$sealed"
	openssl cms -decrypt -binary -inform DER -in "$sealed" -inkey "$work/key.pem" \
		-out "$work/opened.tar" >/dev/null 2>&1
	mkdir "$work/opened" && tar -C "$work/opened" -xf "$work/opened.tar"
	check "the holder of the key reads the input" has "$work/opened/run$runs/bad/crash-abc" BAD-INPUT
	check "and what the program printed" has "$work/opened/run$runs/logs/bad.1.log" SECRET-STACK
	check "the log stays clean" clean "$log"
else
	echo "note: no openssl here; the sealing is not tried"
fi

fuzz r10 none
check "a command that leaves no program did not build" [ "$status" -eq 3 ]
check "and the last line says so, not that it needs a look" has "$log" "::error::fuzz target none did not build"
check "it is not taken for a finding" hasnt "$log" "needs a look"
fuzz r10b broke
check "a command that fails did not build" [ "$status" -eq 3 ]
check "what the command printed is shown, as it is no finding" has "$log" "the compiler said no"
check "and the line is the same" has "$log" "::error::fuzz target broke did not build"
fuzz r10c env
check "an entry gets the environment its command wrote for it" [ "$status" -eq 0 ]
fuzz r11 nothing
check "so is a target the list lacks" [ "$status" -eq 2 ]
fuzz r12 one FUZZ_SECONDS=soon
check "and seconds that are no number" [ "$status" -eq 2 ]
mkdir -p "$work/r13/one/save" "$work/r13/one/kept"
fuzz r13 one
check "a folder that holds an earlier run is not written over" [ "$status" -eq 2 ]

# plan STATUS TEXT LIST-LINES... ; the filters are in $filters.
filters=()
plan() {
	local want=$1 text=$2 got=0
	shift 2
	runs=$((runs + 1))
	printf '%s\n' "$@" >"$work/plan.$runs"
	: >"$work/planned.$runs"
	FUZZ_LIST="$work/plan.$runs" FUZZ_TREE="$root" GITHUB_OUTPUT="$work/planned.$runs" \
		bash "$root/Tools/ci/fuzz-plan.sh" "${filters[@]}" >"$work/plan.$runs.log" 2>&1 || got=$?
	[ "$got" -eq "$want" ] && { has "$work/plan.$runs.log" "$text" || has "$work/planned.$runs" "$text"; }
}
check "the plan names every target" plan 0 'matrix={"include":[{"target":"a"},{"target":"b-2"}]}' \
	"# two" "a x NOTICE true" "" "b-2 x,y NOTICE,Tools/ci true"
filters=("b-*")
check "a pattern takes the targets it meets" plan 0 'matrix={"include":[{"target":"b-2"}]}' \
	"a x NOTICE true" "b-2 x NOTICE true"
filters=("a, b-2")
check "names in one word with commas are taken" plan 0 '{"target":"a"},{"target":"b-2"}' \
	"a x NOTICE true" "b-2 x NOTICE true" "c x NOTICE true"
filters=(a zz)
check "a filter that meets nothing is an error" plan 1 "the filter 'zz' matches no target" "a x NOTICE true"
filters=()
check "a name twice is an error" plan 1 "target 'a' is there twice" "a x NOTICE true" "a y NOTICE true"
# shellcheck disable=SC2016 # the list holds the words as they are
check "a name with other characters is an error" plan 1 "is not a target's name" 'a$(id) x NOTICE true'
check "so is such an entry" plan 1 "is not an entry's name" "a x,Y/z NOTICE true"
check "a line without a command is an error" plan 1 "a line is: target, entries, sources, command" "a x NOTICE"
check "a source the tree lacks is an error" plan 1 "the tree has no 'No/Such'" "a x No/Such true"
check "an empty list is an error" plan 1 "names no target" "# nothing"
filters=(a)
check "a fault in a line the filter leaves out is still an error" plan 1 "the tree has no 'No/Such'" \
	"a x NOTICE true" "b x No/Such true"
filters=()
plan_except() {
	FUZZ_EXCEPT=$1
	export FUZZ_EXCEPT
	shift
	plan "$@"
	local rc=$?
	unset FUZZ_EXCEPT
	return "$rc"
}
check "an excepted target is left out of all" plan_except "try-*" 0 'matrix={"include":[{"target":"a"}]}' \
	"a x NOTICE true" "try-it x NOTICE true"
filters=("t*")
check "a pattern does not take it either" plan_except "try-*" 1 "the filter 't*' matches no target" \
	"a x NOTICE true" "try-it x NOTICE true"
filters=(try-it)
check "its full name does" plan_except "try-*" 0 'matrix={"include":[{"target":"try-it"}]}' \
	"a x NOTICE true" "try-it x NOTICE true"
filters=()
check "the real list is in order" env FUZZ_SECONDS=10800 bash "$root/Tools/ci/fuzz-plan.sh"
runs=$((runs + 1))
status=0
FUZZ_LIST="$work/list" FUZZ_TREE="$root" FUZZ_SECONDS=10800 bash "$root/Tools/ci/fuzz-plan.sh" five \
	>"$work/plan.$runs.log" 2>&1 || status=$?
check "five entries of three hours do not fit one job" [ "$status" -eq 1 ]
check "and the target is named" has "$work/plan.$runs.log" "target 'five' needs 2 times 10800 seconds"

echo "fuzz-run-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
