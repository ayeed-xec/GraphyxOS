#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/bench-baseline.sh names the commit a bench is compared with. Here it
# is asked in small repositories made for the purpose, where each commit either
# had a green run or not: a parent that was never judged must not be the one, a
# merge must not carry a slowdown past the comparison in either order of its
# parents, and a branch that merges an accepted queue must not be judged for the
# queue again. The repositories are made per run under build/, which is kept so
# a failed run can be read afterwards.
#
#   bash Tests/gates/bench-baseline-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/bench-baseline-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
gate=$root/Tools/ci/bench-baseline.sh

passed=0
failed=0

# A repository named by $repo; commits are named by tags.
git_in() {
	git -C "$repo" -c user.name=test -c user.email=test@example.invalid \
		-c commit.gpgsign=false -c tag.gpgsign=false "$@"
}

new_repo() { # new_repo <name>: a main branch whose first commit "base" has a bench
	repo=$work/$1
	mkdir -p "$repo/Kernel/libcc_kext" "$repo/Tests/host/libcc_kext_bench" "$repo/Docs"
	git init -q -b main "$repo"
	echo 'BENCH_JSON' >"$repo/Tests/host/libcc_kext_bench/run.sh"
	echo 'speed 100' >"$repo/Kernel/libcc_kext/code.c"
	echo 'text' >"$repo/Docs/notes.md"
	git_in add -A
	git_in commit -q -m base
	git_in tag base
	: >"$repo.green"
}

commit() { # commit <tag> code|docs|test|bench <content>: one commit on the branch checked out
	case $2 in
	code) echo "$3" >"$repo/Kernel/libcc_kext/code.c" ;;
	test) echo "$3" >"$repo/Tests/host/other.c" ;;
	bench) echo "$3" >"$repo/Tests/host/libcc_kext_bench/bench.c" ;;
	docs) echo "$3" >"$repo/Docs/notes.md" ;;
	esac
	git_in add -A
	git_in commit -q -m "$1"
	git_in tag "$1"
}

merge() { # merge <tag> <other>: merge <other> into the branch checked out
	git_in merge -q --no-ff -m "$1" "$2"
	git_in tag "$1"
}

green() { # green <tag>...: the corecrypto run of these commits was green
	local tag
	for tag in "$@"; do git_in rev-parse "$tag^{commit}" >>"$repo.green"; done
}

expect() { # expect <label> <head tag> <wanted tag, or "none">
	local label=$1 want=$3 rc=0 out got
	out=$(cd "$repo" && BENCH_ACCEPTED_FILE="$repo.green" bash "$gate" "$2" main 2>"$repo.why") || rc=$?
	if [ "$want" = none ]; then
		got=none
		[ "$rc" -ne 0 ] || got=$out
	else
		want=$(git_in rev-parse "$want^{commit}")
		got=$out
	fi
	if [ "$got" = "$want" ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (got ${got:-nothing}, exit $rc, wanted $want)" >&2
		cat "$repo.why" >&2
	fi
}

# differs <label> <a> <b>: the two commits have another program, so the
# comparison judges them.
differs() {
	if [ "$(git_in rev-parse "$2:Kernel/libcc_kext")" != "$(git_in rev-parse "$3:Kernel/libcc_kext")" ]; then
		passed=$((passed + 1))
		echo "ok: $1"
	else
		failed=$((failed + 1))
		echo "FAIL: $1" >&2
	fi
}

# One branch, commit after commit.
new_repo line
git_in checkout -q -b b-work
commit first code 'speed 99'
green first
commit second code 'speed 98'
expect "a parent with a green run is the one" second first
commit slow code 'speed 50'
commit after docs 'more text'
expect "a parent that was never judged is not the one" after first
differs "so what it slowed is still compared" after first
green slow
expect "the same parent, once its run was green, is" after slow
git_in checkout -q -b b-fresh main
commit one code 'speed 97'
expect "a parent in the main branch needs no run" one base
commit two docs 'text two'
commit three docs 'text three'
expect "the search goes back to the main branch" three base

# A slowdown that nobody judged, merged with the main branch in either order.
new_repo sneak
git_in checkout -q -b b-side
commit slow code 'speed 50'
git_in checkout -q main
commit ahead docs 'main moved'
git_in checkout -q -b b-carrier main
merge into-main slow
expect "a merge is not compared with its unjudged second parent" into-main ahead
differs "so the slowdown it brings is compared" into-main ahead
git_in checkout -q b-side
merge main-into ahead
expect "nor with its unjudged first parent" main-into base
differs "so that slowdown is compared as well" main-into base
commit after-both docs 'after the merge'
expect "nor is a commit after that merge" after-both base

# A branch without changes to the library merges a queue that was judged.
new_repo queue
git_in checkout -q -b b-queue
commit queued code 'speed 96'
green queued
git_in checkout -q -b b-feature main
commit feature docs 'a feature'
green feature
merge with-queue queued
expect "a merge of an accepted queue is compared with the queue" with-queue queued
# The same, but the queue's own run was not green.
new_repo queue-red
git_in checkout -q -b b-queue
commit queued code 'speed 96'
git_in checkout -q -b b-feature main
commit feature docs 'a feature'
green feature
merge with-queue queued
expect "a queue that was not accepted is judged in the merge" with-queue feature
differs "against a commit without the queue" with-queue feature

# Both sides changed the program: no parent has the program of the merge.
new_repo both
git_in checkout -q -b b-queue
commit queued code 'speed 96'
green queued
git_in checkout -q -b b-feature main
commit feature bench 'another way to measure'
green feature
merge combined queued
expect "a merge with a program of its own is compared with its first parent" combined feature

# A branch that only adds a suite of its own takes in the main branch, which has
# changed the library since: it is not judged for what the main branch did.
new_repo suite
git_in checkout -q -b b-suite
commit suite test 'a suite of its own'
git_in checkout -q main
commit moved code 'speed 96'
git_in checkout -q b-suite
merge taken-in moved
expect "a suite of its own leaves the program the same" taken-in moved
commit later code 'speed 50'
expect "nor is the commit after that merge judged for the main branch" later moved
differs "but for what it slowed itself" later moved

# What the gate takes for the program holds every file the bench includes.
bench=$root/Tests/host/libcc_kext_bench
program=$(grep '^program=' "$gate")
suites=(libcc_kext_bench)
while IFS= read -r line; do
	suites+=("${line##*/}")
done < <(grep -hoE '#include "\.\./[^/"]+' "$bench"/*.[ch] | sort -u)
for suite in "${suites[@]}"; do
	if grep -qE "Tests/host/${suite}[ )]" <<<"$program"; then
		passed=$((passed + 1))
		echo "ok: $suite is part of the program"
	else
		failed=$((failed + 1))
		echo "FAIL: the bench is built from $suite, which $gate does not compare" >&2
	fi
done

# The main branch itself: the merge commit of a pull request.
new_repo landed
git_in checkout -q -b b-topic
commit topic code 'speed 95'
git_in checkout -q main
merge landing topic
expect "on the main branch a merge is compared with the parent it equals" landing topic
git_in checkout -q main
commit direct code 'speed 94'
expect "and a plain commit there with the one before" direct landing

# No bench to compare with.
new_repo bare
git_in checkout -q -b b-old
git_in rm -q Tests/host/libcc_kext_bench/run.sh
commit no-bench docs 'before the bench'
commit still-none docs 'still none'
expect "without a bench before it there is nothing to compare with" still-none none
repo=$work/bare
rc=0
(cd "$repo" && BENCH_ACCEPTED_FILE="$repo.green" bash "$gate" no-such-commit main) >/dev/null 2>&1 || rc=$?
if [ "$rc" -ne 0 ]; then
	passed=$((passed + 1))
	echo "ok: a name that is no commit fails"
else
	failed=$((failed + 1))
	echo "FAIL: a name that is no commit passed" >&2
fi

# Nobody to ask: no list and no GitHub. Only the main branch is accepted then.
repo=$work/line
out=$(cd "$repo" && env -u BENCH_ACCEPTED_FILE -u GITHUB_REPOSITORY bash "$gate" second main 2>/dev/null) || out=
if [ "$out" = "$(git_in rev-parse base)" ]; then
	passed=$((passed + 1))
	echo "ok: without an answer about runs the comparison reaches the main branch"
else
	failed=$((failed + 1))
	echo "FAIL: without an answer about runs the commit was ${out:-none}" >&2
fi

echo "bench-baseline-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
