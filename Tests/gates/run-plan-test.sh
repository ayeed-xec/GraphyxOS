#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A gate that cannot fail proves nothing, and Tools/ci/run-plan.sh decides
# whether a run tests anything at all (ADR-870). It is fed fixed events and run
# lists here: each case where the work may be left to another run, and beside it
# the cases where it may not.
#
#   bash Tests/gates/run-plan-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/run-plan-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
plan=$root/Tools/ci/run-plan.sh

passed=0
failed=0
cases=0

# expect <true|false> <label> <NAME=value>...: the answer for that environment.
expect() {
	local want=$1 label=$2 got
	shift 2
	cases=$((cases + 1))
	: >"$work/output.$cases"
	env -i PATH="$PATH" GITHUB_REPOSITORY=owner/repo PLAN_WORKFLOW=ci.yml \
		PLAN_RUNS_FILE="$work/runs" PLAN_WAIT=0 GITHUB_OUTPUT="$work/output.$cases" "$@" \
		bash "$plan" >"$work/out.$cases" 2>&1
	got=$(cat "$work/output.$cases")
	if [ "$got" = "run=$want" ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (got '$got', wanted run=$want)" >&2
		cat "$work/out.$cases" >&2
	fi
}

cat >"$work/runs" <<'RUNS'
push wp/a aaaa success
push wp/b bbbb failure
push wp/c cccc none
push main dddd success
pull_request wp/e eeee success
push wp/f ffff cancelled
RUNS

pr=(GITHUB_EVENT_NAME=pull_request PLAN_HEAD_REPO=owner/repo)
expect false "a pull request from a wp branch of this repository is left to the push run" \
	"${pr[@]}" PLAN_HEAD_REF=wp/a PLAN_HEAD_SHA=aaaa
expect false "and so when that push run has not been listed yet" \
	"${pr[@]}" PLAN_HEAD_REF=wp/new PLAN_HEAD_SHA=9999
expect true "a pull request from a fork runs" \
	GITHUB_EVENT_NAME=pull_request PLAN_HEAD_REPO=other/repo PLAN_HEAD_REF=wp/a PLAN_HEAD_SHA=aaaa
expect true "a pull request from a fork runs whatever its branch is called" \
	GITHUB_EVENT_NAME=pull_request PLAN_HEAD_REPO=other/repo PLAN_HEAD_REF=main PLAN_HEAD_SHA=aaaa
expect true "a pull request without a head repository runs" \
	GITHUB_EVENT_NAME=pull_request PLAN_HEAD_REF=wp/a PLAN_HEAD_SHA=aaaa
expect true "a pull request from a branch that no push triggers runs" \
	"${pr[@]}" PLAN_HEAD_REF=fix/a PLAN_HEAD_SHA=aaaa
expect true "a branch that only starts like wp runs" \
	"${pr[@]}" PLAN_HEAD_REF=wpx/a PLAN_HEAD_SHA=aaaa

filtered=("${pr[@]}" PLAN_PUSH_FILTERED=1)
expect false "filtered: a pull request whose head has a push run is left to it" \
	"${filtered[@]}" PLAN_HEAD_REF=wp/a PLAN_HEAD_SHA=aaaa
expect false "filtered: a push run that is still going counts" \
	"${filtered[@]}" PLAN_HEAD_REF=wp/c PLAN_HEAD_SHA=cccc
expect false "filtered: a failed push run counts, its failure is on the commit" \
	"${filtered[@]}" PLAN_HEAD_REF=wp/b PLAN_HEAD_SHA=bbbb
expect true "filtered: a head without a push run runs" \
	"${filtered[@]}" PLAN_HEAD_REF=wp/new PLAN_HEAD_SHA=9999
expect true "filtered: a pull request run of the head is not a push run" \
	"${filtered[@]}" PLAN_HEAD_REF=wp/e PLAN_HEAD_SHA=eeee
expect true "filtered: without an answer from GitHub the pull request runs" \
	"${filtered[@]}" PLAN_HEAD_REF=wp/a PLAN_HEAD_SHA=aaaa PLAN_RUNS_FILE="$work/absent"

expect true "a push to a branch runs" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/wp/a GITHUB_SHA=aaaa
expect false "a push to main of a commit that passed on its branch does not run again" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=aaaa
expect true "a push to main of a commit whose branch run failed runs" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=bbbb
expect true "a push to main of a commit whose branch run is still going runs" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=cccc
expect true "a push to main of a commit whose branch run was cancelled runs" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=ffff
expect true "an earlier run on main itself proves nothing" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=dddd
expect true "a pull request run proves nothing for main" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=eeee
expect true "a push to main of a commit no run knows, a merge commit, runs" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=9999
expect true "a push to main runs without an answer from GitHub" \
	GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main GITHUB_SHA=aaaa PLAN_RUNS_FILE="$work/absent"

expect false "a stage1-llvm run that may start nothing starts nothing" \
	GITHUB_EVENT_NAME=workflow_run PLAN_RERUN=false PLAN_RERUN_SHA=9999
expect true "after stage1-llvm a commit that has not passed runs" \
	GITHUB_EVENT_NAME=workflow_run PLAN_RERUN=true PLAN_RERUN_SHA=bbbb
expect false "after stage1-llvm a commit that passed does not run again" \
	GITHUB_EVENT_NAME=workflow_run PLAN_RERUN=true PLAN_RERUN_SHA=eeee
expect true "a run by hand runs" GITHUB_EVENT_NAME=workflow_dispatch
expect true "a scheduled run runs" GITHUB_EVENT_NAME=schedule

echo "run-plan-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
