#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Say whether this run of a workflow has to do its work, so that a commit is
# tested once (ADR-870). A workflow's first job runs this and the others read
# its answer. The answer is `run=true` or `run=false` in GITHUB_OUTPUT, and a
# line that says why.
#
# A commit is tested by the run of its push. So:
#
#   - a pull request whose head is a branch of this repository that a push also
#     triggers (main, wp/**) does not run: the push run of the same commit does,
#     and its checks are on that commit. Where the push trigger of the workflow
#     has a path filter (PLAN_PUSH_FILTERED=1) a push run is not certain, so
#     GitHub is asked for one for the head commit, three times 20 s apart,
#     and without one the pull request runs;
#   - any other pull request runs: one from a fork, or from a branch that no push
#     triggers, has no push run in this repository;
#   - a push to main does not run when the same commit already has a successful
#     push run of this workflow from its branch: a fast-forward brings the tested
#     commit itself, with the same tree and the same workflow file. A merge commit,
#     a failed or missing run, and a filtered workflow that did not run on the
#     branch head have no such run, and main runs in full;
#   - a run that stage1-llvm started (workflow_run) runs when PLAN_RERUN=true and
#     the commit's own push or pull request run has not passed;
#   - everything else runs.
#
# Whether a run exists is GitHub's to say. Without an answer the work is done:
# more is run, never less.
#
# Environment: GITHUB_EVENT_NAME, GITHUB_REPOSITORY, GITHUB_REF, GITHUB_SHA and
# GITHUB_OUTPUT as Actions sets them, GH_TOKEN for gh, and
#   PLAN_WORKFLOW       the workflow's file name, as ci.yml
#   PLAN_PUSH_FILTERED  1 when the workflow's push trigger has a path filter
#   PLAN_HEAD_REPO, PLAN_HEAD_REF, PLAN_HEAD_SHA   of a pull request's head
#   PLAN_RERUN, PLAN_RERUN_SHA   of a workflow_run: may it run, and for which commit
#   PLAN_RUNS_FILE      for tests: the runs, `event branch commit conclusion` a
#                       line, in place of asking GitHub
#   PLAN_WAIT           seconds between two questions (20)
set -euo pipefail

workflow=${PLAN_WORKFLOW:?PLAN_WORKFLOW names the workflow file}
event=${GITHUB_EVENT_NAME:?}
repo=${GITHUB_REPOSITORY:?}

answer() { # answer <true|false> <why>
	echo "run-plan: run=$1: $2"
	if [ -n "${GITHUB_OUTPUT:-}" ]; then
		echo "run=$1" >>"$GITHUB_OUTPUT"
	fi
	exit 0
}

# runs COMMIT: the runs of this workflow for the commit, `event branch commit
# conclusion` a line (conclusion `none` while it runs). Fails without an answer.
runs() {
	if [ -n "${PLAN_RUNS_FILE:-}" ]; then
		while read -r r_event r_branch r_commit r_conclusion; do
			[ "$r_commit" != "$1" ] || echo "$r_event $r_branch $r_commit $r_conclusion"
		done <"$PLAN_RUNS_FILE"
		return 0
	fi
	command -v gh >/dev/null 2>&1 || return 1
	gh api -X GET "repos/$repo/actions/workflows/$workflow/runs" \
		-f head_sha="$1" -f per_page=100 \
		--jq '.workflow_runs[] | [.event, .head_branch, .head_sha, (.conclusion // "none")] | join(" ")'
}

# has_run COMMIT WHAT: true when the commit has a run of that kind.
#   push            a push run, whatever its state
#   branch-success  a successful push run from a branch other than main
#   own-success     a successful push or pull request run
has_run() {
	local list r_event r_branch r_commit r_conclusion
	list=$(runs "$1") || return 2
	while read -r r_event r_branch r_commit r_conclusion; do
		[ -n "$r_event" ] || continue
		case $2 in
		push) [ "$r_event" != push ] || return 0 ;;
		branch-success)
			if [ "$r_event" = push ] && [ "$r_branch" != main ] && [ "$r_conclusion" = success ]; then
				return 0
			fi
			;;
		own-success)
			if [ "$r_conclusion" = success ]; then
				case $r_event in push | pull_request) return 0 ;; esac
			fi
			;;
		esac
	done <<<"$list"
	return 1
}

case $event in
pull_request)
	head_repo=${PLAN_HEAD_REPO:-}
	head_ref=${PLAN_HEAD_REF:-}
	head_sha=${PLAN_HEAD_SHA:?PLAN_HEAD_SHA is the head commit of the pull request}
	[ "$head_repo" = "$repo" ] || answer true "the head is in ${head_repo:-another repository}, which has no push run here"
	case $head_ref in
	main | wp/*) ;;
	*) answer true "no push triggers this workflow for the branch $head_ref" ;;
	esac
	[ "${PLAN_PUSH_FILTERED:-0}" = 1 ] ||
		answer false "the push run of $head_ref tests $head_sha"
	for try in 1 2 3; do
		code=0
		has_run "$head_sha" push || code=$?
		case $code in
		0) answer false "a push run of $workflow tests $head_sha" ;;
		2) answer true "GitHub did not say whether a push run tests $head_sha" ;;
		esac
		[ "$try" -eq 3 ] || sleep "${PLAN_WAIT:-20}"
	done
	answer true "no push run of $workflow for $head_sha: its paths did not match that push"
	;;
push)
	[ "${GITHUB_REF:-}" = refs/heads/main ] || answer true "the push run of ${GITHUB_REF:-a branch}"
	sha=${GITHUB_SHA:?}
	code=0
	has_run "$sha" branch-success || code=$?
	case $code in
	0) answer false "$sha passed $workflow in the push run of its branch" ;;
	2) answer true "GitHub did not say whether $sha was tested on its branch" ;;
	esac
	answer true "$sha has no successful push run of $workflow from a branch"
	;;
workflow_run)
	[ "${PLAN_RERUN:-false}" = true ] || answer false "this stage1-llvm run starts nothing here"
	sha=${PLAN_RERUN_SHA:?PLAN_RERUN_SHA is the commit stage1-llvm built}
	code=0
	has_run "$sha" own-success || code=$?
	[ "$code" -ne 0 ] || answer false "the own run of $sha passed already"
	answer true "$sha has not passed $workflow yet"
	;;
*)
	answer true "a run by $event"
	;;
esac
