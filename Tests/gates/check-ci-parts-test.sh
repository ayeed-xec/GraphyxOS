#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A gate that cannot fail proves nothing, so Tools/ci/check-ci-parts.sh is fed
# copies of the real files with one defect each: a step outside every part, a
# part or a shard or a boot group that no job runs, a job for what is not
# there, and a boot script that is in no line. The real files must pass.
#
#   bash Tests/gates/check-ci-parts-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/check-ci-parts-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
gate=$root/Tools/ci/check-ci-parts.sh

gates=$(<"$root/Tools/ci/gates.sh") || exit 1
workflow=$(<"$root/.github/workflows/ci.yml") || exit 1
groups=$(<"$root/Tests/boot/ci-groups.txt") || exit 1
mkdir "$work/boot" || exit 1
for path in "$root"/Tests/boot/*.sh; do
	: >"$work/boot/${path##*/}"
done

passed=0
failed=0
cases=0

# expect <want exit> <label> <gates text> <workflow text> <groups text> [boot dir]
expect() {
	local want=$1 label=$2 rc=0 dir
	cases=$((cases + 1))
	dir=$work/case.$cases
	mkdir "$dir" || exit 1
	printf '%s\n' "$3" >"$dir/gates.sh"
	printf '%s\n' "$4" >"$dir/ci.yml"
	printf '%s\n' "$5" >"$dir/groups.txt"
	CI_PARTS_GATES=$dir/gates.sh CI_PARTS_WORKFLOW=$dir/ci.yml CI_PARTS_GROUPS=$dir/groups.txt \
		CI_PARTS_BOOT=${6:-$work/boot} bash "$gate" >"$dir/out.txt" 2>&1 || rc=$?
	if [ "$rc" -eq "$want" ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (exit $rc, wanted $want)" >&2
		cat "$dir/out.txt" >&2
	fi
}

# changed <text> <from> <to>: the text with its first <from> replaced, which has to be there.
changed() {
	case $1 in
	*"$2"*) printf '%s\n' "${1/"$2"/"$3"}" ;;
	*)
		echo "error: the fixture has no '$2' to change" >&2
		exit 1
		;;
	esac
}

expect 0 "the files as they are pass" "$gates" "$workflow" "$groups"

expect 1 "a step after the last block is in no part" \
	"$gates"$'\nstep "a new gate nobody gave a part"' "$workflow" "$groups"
text=$(changed "$gates" $'\nfi # part\n' $'\n') || exit 1
expect 1 "a block that is not closed" "$text" "$workflow" "$groups"
text=$(changed "$gates" 'if part tree; then' 'if part forest; then') || exit 1
expect 1 "a block for a part that does not exist" "$text" "$workflow" "$groups"

text=$(changed "$workflow" 'part: [checks, tree, ' 'part: [checks, ') || exit 1
expect 1 "no job runs the tree part" "$gates" "$text" "$groups"
text=$(changed "$workflow" "'tests:3/8', " '') || exit 1
expect 1 "no job runs one shard of the tests" "$gates" "$text" "$groups"
text=$(changed "$workflow" "'tests:3/8'" "'tests:3/9'") || exit 1
expect 1 "shards of two different counts" "$gates" "$text" "$groups"
text=$(changed "$workflow" "'tests:3/8'" "'tests:2/8'") || exit 1
expect 1 "a shard twice and another not at all" "$gates" "$text" "$groups"
text=$(changed "$workflow" 'part: [checks, ' 'part: [checks, docs, ') || exit 1
expect 1 "a job for a part gates.sh does not have" "$gates" "$text" "$groups"
text=$(changed "$workflow" '        part: [' '        parts: [') || exit 1
expect 1 "a workflow without the list of parts" "$gates" "$text" "$groups"

text=$(changed "$workflow" 'group: [devices, arm64-smp4, userland, smp]' 'group: [devices, arm64-smp4, userland]') || exit 1
expect 1 "no job runs the smp boot group" "$gates" "$text" "$groups"
text=$(changed "$workflow" 'group: [devices, ' 'group: [devices, none, ') || exit 1
expect 1 "a job for the group of what is not run" "$gates" "$text" "$groups"
text=$(changed "$workflow" 'group: [devices, ' 'group: [devices, later, ') || exit 1
expect 1 "a job for a boot group without a test" "$gates" "$text" "$groups"
text=$(changed "$groups" $'\nuserland Tests/boot/smoke-objc.sh' '') || exit 1
expect 1 "a boot script that is in no line" "$gates" "$workflow" "$text"
expect 1 "a line for a script that is not there" \
	"$gates" "$workflow" "$groups"$'\ndevices Tests/boot/smoke-absent.sh'
expect 1 "a line that is not a script under Tests/boot" \
	"$gates" "$workflow" "$groups"$'\ndevices Tools/ci/gates.sh'
: >"$work/boot/smoke-new.sh"
expect 1 "a new boot script that nobody listed" "$gates" "$workflow" "$groups"

echo "check-ci-parts-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
