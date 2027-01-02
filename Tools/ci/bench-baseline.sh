#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Print the commit whose libcc_kext bench HEAD_REV is compared with
# (Tools/ci/bench-compare.sh). It is the nearest commit before HEAD_REV that was
# accepted, and a commit is accepted in one of two ways only:
#
#   - it is in MAIN_REF, where nothing arrives without its checks; or
#   - the corecrypto workflow ended green on it, so it was itself compared with
#     an accepted commit and stayed inside the limit.
#
# The parent as such is not accepted. A push whose run failed or was cancelled
# was never judged, and comparing the next commit with it would let whatever it
# slowed pass unseen; so the first parents are followed back until one is
# accepted, and the comparison covers everything since.
#
# A merge is compared with a parent other than the first only when that parent
# has the same program, that is the directories the bench is built from, and is
# accepted. Then the two programs are the same one, and it was
# judged in that parent's own run: a branch that merges a queue of other
# branches is not judged for the whole queue again. A merge cannot carry a
# slowdown past this. If the parent with the same program was not accepted, it
# is not chosen, and the first parents lead to a commit that has another
# program; if it was, the slowdown would have failed its run. The same holds for
# a merge met on the way back: what came after it is judged, the queue is not.
#
# Whether a run was green is GitHub's to say. Without an answer (no network, no
# token, no gh) a commit is not accepted, and the comparison reaches further
# back: more is judged, never less.
#
# Exit: 0 and the commit on stdout; 1 when no accepted commit has a bench that
# writes BENCH_JSON. Why this commit goes to stderr.
#
# Usage: Tools/ci/bench-baseline.sh HEAD_REV [MAIN_REF]
#   GITHUB_REPOSITORY, GH_TOKEN  the repository asked, and the token of gh
#   BENCH_ACCEPTED_FILE          for tests: the commits with a green run, one a
#                                line, in place of asking GitHub
set -euo pipefail

usage="usage: bench-baseline.sh HEAD_REV [MAIN_REF]"
head=$(git rev-parse --verify --quiet "${1:?$usage}^{commit}") || {
	echo "error: $1 is not a commit" >&2
	exit 1
}
main_ref=${2:-origin/main}
main=$(git rev-parse --verify --quiet "$main_ref^{commit}") || {
	echo "error: $main_ref is not a commit; the history of the main branch is needed" >&2
	exit 1
}
workflow=corecrypto.yml
harness=Tests/host/libcc_kext_bench/run.sh
# What the bench is built from, and no more: with all of Tests/host here, a branch
# that only added a suite of its own was judged for the changes of the main branch.
# Tests/gates/bench-baseline-test.sh compares this with the files' #include lines.
program=(Kernel/libcc_kext Tests/host/libcc_kext_bench Tests/host/libcc_kext_rsa_openssl)
# So many first parents without an accepted one mean a history this script was
# not written for; the place where HEAD_REV left the main branch is then the answer.
reach=200

# green_run COMMIT: true when the corecrypto workflow ended green on it.
green_run() {
	local runs
	if [ -n "${BENCH_ACCEPTED_FILE:-}" ]; then
		grep -qxF "$1" "$BENCH_ACCEPTED_FILE"
		return
	fi
	[ -n "${GITHUB_REPOSITORY:-}" ] && command -v gh >/dev/null 2>&1 || return 1
	runs=$(gh api -X GET "repos/$GITHUB_REPOSITORY/actions/workflows/$workflow/runs" \
		-f head_sha="$1" -f status=success -f per_page=1 --jq .total_count 2>/dev/null) || return 1
	[[ $runs =~ ^[0-9]+$ ]] && [ "$runs" -gt 0 ]
}

# accepted COMMIT: true, and in $why how, when the commit may be compared with.
accepted() {
	if git merge-base --is-ancestor "$1" "$main"; then
		why="it is in $main_ref"
	elif green_run "$1"; then
		why="its own corecrypto run was green"
	else
		return 1
	fi
}

has_bench() {
	git grep -q BENCH_JSON "$1" -- "$harness" 2>/dev/null
}

same_program() {
	local path
	for path in "${program[@]}"; do
		[ "$(git rev-parse --quiet --verify "$1:$path")" = "$(git rev-parse --quiet --verify "$2:$path")" ] ||
			return 1
	done
}

chosen() {
	echo "bench-baseline: $1: $2" >&2
	echo "$1"
	exit 0
}

parents=()
while IFS= read -r line; do parents+=("$line"); done < <(git rev-parse "$head^@")
[ "${#parents[@]}" -gt 0 ] || {
	echo "error: $head has no parent to compare with" >&2
	exit 1
}

why=
# same_parent COMMIT: for a merge, the accepted parent with its program, in $same.
same_parent() {
	local parent sides=()
	while IFS= read -r parent; do sides+=("$parent"); done < <(git rev-parse "$1^@")
	[ "${#sides[@]}" -gt 1 ] || return 1
	for parent in "${sides[@]}"; do
		if same_program "$parent" "$1" && has_bench "$parent" && accepted "$parent"; then
			same=$parent
			return 0
		fi
	done
	return 1
}
if same_parent "$head"; then
	chosen "$same" "a parent of the merge with the same program, and $why"
fi

# One side of a merge can predate the bench and has no numbers to compare.
start=
for parent in "${parents[@]}"; do
	if has_bench "$parent"; then
		start=$parent
		break
	fi
done
[ -n "$start" ] || {
	echo "error: no parent of $head has a bench harness that writes BENCH_JSON" >&2
	exit 1
}

commit=$start
passed=0
while [ "$passed" -lt "$reach" ]; do
	if accepted "$commit"; then
		if [ "$passed" -eq 0 ]; then
			chosen "$commit" "the parent, and $why"
		fi
		chosen "$commit" "$passed commits before it were never accepted, and $why"
	fi
	if same_parent "$commit"; then
		chosen "$same" "the program of the merge $commit, and $why"
	fi
	echo "bench-baseline: $commit was not accepted (no green corecrypto run, not in $main_ref)" >&2
	commit=$(git rev-parse --verify --quiet "$commit^1") || break
	has_bench "$commit" || break
	passed=$((passed + 1))
done

commit=$(git merge-base "$head" "$main") || commit=
if [ -n "$commit" ] && [ "$commit" != "$head" ] && has_bench "$commit"; then
	chosen "$commit" "where it left $main_ref; no nearer commit was accepted"
fi
echo "error: no accepted commit before $head has a bench harness that writes BENCH_JSON" >&2
exit 1
