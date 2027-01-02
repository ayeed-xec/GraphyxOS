#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Tools/ci/changed-jobs.sh decides whether the host suites of corecrypto.yml run
# (ADR-875), so it is fed fixed lists of changed files: the suites may be left
# out only when every changed file is a probe outside keymgr, the probes only
# when none is a probe, and whenever the files are not known both run.
#
#   bash Tests/gates/changed-jobs-test.sh
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
base=${BUILD_DIR:-$root/build}/changed-jobs-test
mkdir -p "$base" || exit 1
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
script=$root/Tools/ci/changed-jobs.sh

passed=0
failed=0
cases=0
# expect <suites> <probes> <label> <event> <changed path>...
expect() {
	local suites=$1 probes=$2 label=$3 event=$4 got
	shift 4
	cases=$((cases + 1))
	printf '%s\n' "$@" >"$work/files.$cases"
	: >"$work/output.$cases"
	env -i PATH="$PATH" GITHUB_EVENT_NAME="$event" CHANGED_FILES="$work/files.$cases" \
		GITHUB_OUTPUT="$work/output.$cases" bash "$script" >"$work/out.$cases" 2>&1
	got=$(tr '\n' ' ' <"$work/output.$cases")
	if [ "$got" = "suites=$suites probes=$probes " ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (got '$got', wanted suites=$suites probes=$probes)" >&2
		cat "$work/out.$cases" >&2
	fi
}

expect false true "a probe alone compiles the probes and runs no suite" push \
	Tests/probes/coregraphics/clip/main.c
expect false true "the header of the probes is a probe" pull_request Tests/probes/probe.h
expect true true "a probe that a host suite compiles runs the suites" push \
	Tests/probes/commoncrypto/modes/main.c
expect true true "so does the other one" push Tests/probes/commoncrypto/publickey/main.c
expect true true "a stored result that a host suite compares with runs the suites" push \
	"Tests/probes/results/20261231T105334Z-Mac15,6-25D125-disk.txt"
expect true true "the runner of the probes, which the gates lint, runs the suites" push Tests/probes/run.sh
expect false true "a new probe nothing names is a probe alone" push Tests/probes/new/thing/main.c
expect true false "a suite alone runs the suites" push Kernel/libcc_kext/src/aes.c
expect true true "a probe and a suite run both" pull_request \
	Tests/probes/syscall/open-close/main.c Tests/host/libcc_kext_aes_kat/run.sh
expect true true "the keymgr probes still start the suites" push Tests/probes/keymgr/lookup/main.c
expect true false "a path that only starts like the probes is not one" push Tests/probes-old/x.c
expect true false "the workflow file runs the suites" push .github/workflows/corecrypto.yml
expect true true "no changed file known runs both" push ''
expect true true "a run by hand runs both" workflow_dispatch Tests/probes/run.sh
expect true true "a scheduled run runs both" schedule Kernel/libcc_kext/src/aes.c

# branch <suites> <probes> <label> <what GitHub says differs from main>...
# The push of a branch other than main: its own commits are not asked.
# A path "-" stands for no answer from GitHub.
branch() {
	local suites=$1 probes=$2 label=$3 got answer
	shift 3
	cases=$((cases + 1))
	answer=$work/compare.$cases
	if [ "${1:-}" = - ]; then answer=$work/none.$cases; else printf '%s\n' "$@" >"$answer"; fi
	: >"$work/output.$cases"
	env -i PATH="$PATH" GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/wp/x CHANGED_COMPARE="$answer" \
		CHANGED_BASE=0123 CHANGED_HEAD=4567 \
		GITHUB_OUTPUT="$work/output.$cases" bash "$script" >"$work/out.$cases" 2>&1
	got=$(tr '\n' ' ' <"$work/output.$cases")
	if [ "$got" = "suites=$suites probes=$probes " ]; then
		passed=$((passed + 1))
		echo "ok: $label"
	else
		failed=$((failed + 1))
		echo "FAIL: $label (got '$got', wanted suites=$suites probes=$probes)" >&2
		cat "$work/out.$cases" >&2
	fi
}
branch true true "a branch whose earlier push changed a suite owes the suites after a probes push" \
	Tests/probes/coregraphics/clip/main.c Kernel/libcc_kext/src/aes.c
branch false true "a branch that differs from main in probes only owes the probes only" \
	Tests/probes/coregraphics/clip/main.c Tests/probes/new/thing/main.c
branch true false "a branch that differs in suites only owes the suites only" Kernel/libcc_kext/src/aes.c
branch true true "no answer from GitHub runs both" -
many=()
for ((i = 0; i < 300; i++)); do many+=("Tests/probes/new/p$i/main.c"); done
branch true true "300 files, GitHub's limit, run both" "${many[@]}"
branch false true "299 probes are still probes only" "${many[@]:1}"

# A push to main is compared with the commit before it, by git.
cases=$((cases + 1))
: >"$work/output.$cases"
env -i PATH="$PATH" GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main CHANGED_BASE=0000000000000000000000000000000000000000 \
	CHANGED_HEAD=HEAD GITHUB_OUTPUT="$work/output.$cases" bash "$script" >/dev/null 2>&1
if [ "$(tr '\n' ' ' <"$work/output.$cases")" = "suites=true probes=true " ]; then
	passed=$((passed + 1))
	echo "ok: a new branch, with no commit before, runs both"
else
	failed=$((failed + 1))
	echo "FAIL: a new branch did not run both" >&2
fi
cases=$((cases + 1))
: >"$work/output.$cases"
(cd "$root" && env -i PATH="$PATH" GITHUB_EVENT_NAME=push GITHUB_REF=refs/heads/main CHANGED_BASE=1111111111111111111111111111111111111111 \
	CHANGED_HEAD=HEAD GITHUB_OUTPUT="$work/output.$cases" bash "$script" >/dev/null 2>&1)
if [ "$(tr '\n' ' ' <"$work/output.$cases")" = "suites=true probes=true " ]; then
	passed=$((passed + 1))
	echo "ok: a commit that is not here runs both"
else
	failed=$((failed + 1))
	echo "FAIL: a missing commit did not run both" >&2
fi

echo "changed-jobs-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
