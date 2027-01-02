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
expect false false "a path that only starts like the probes is not one, and no suite's either" push Tests/probes-old/x.c
expect false false "a file of no suite and no probe owes neither" push Docs/DECISIONS.md Kernel/xnu/README.md
expect true false "one file of a suite among others owes the suites" push Docs/DECISIONS.md Tests/host/apfs_core/run.sh
expect true false "the list of the suites' paths is a suite's file" push Tools/ci/host-suite-paths.txt
expect true false "so is the script that runs the suites" push Tools/ci/run-host-suites.sh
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

if grep -qE '^[[:space:]]+paths(-ignore)?:' "$root/.github/workflows/corecrypto.yml"; then
	failed=$((failed + 1))
	echo "FAIL: corecrypto.yml has a path filter again; the plan job decides alone (ADR-883)" >&2
else
	passed=$((passed + 1))
	echo "ok: the workflow has no path filter"
fi
# Every suite that run-host-suites.sh runs is owed for by a pattern of the
# list: its folder names are read from that script's list of suites.
patterns=()
while IFS= read -r pattern || [ -n "$pattern" ]; do
	case $pattern in "" | \#*) continue ;; esac
	patterns+=("$pattern")
done <"$root/Tools/ci/host-suite-paths.txt"
missing=0
found=0
inside=no
while IFS= read -r line; do
	case $line in "suites=("*) inside=yes ;; esac
	[ "$inside" = yes ] || continue
	for word in $line; do
		# shellcheck disable=SC2016 # the words of that script, as they stand
		[[ $word == *'"$root"/Tests/host/'* ]] || continue
		word=${word#*Tests/host/}
		word=${word%%/*}
		for suite in "$root"/Tests/host/$word/; do
			[ -f "$suite/run.sh" ] || continue
			found=$((found + 1))
			path=Tests/host/$(basename "$suite")/run.sh
			covered=no
			for pattern in "${patterns[@]}"; do
				# shellcheck disable=SC2254 # a pattern is meant
				case $path in $pattern) covered=yes ;; esac
			done
			[ "$covered" = yes ] || {
				missing=$((missing + 1))
				echo "FAIL: no pattern of host-suite-paths.txt covers $path" >&2
			}
		done
	done
	case $line in *")") inside=no ;; esac
done <"$root/Tools/ci/run-host-suites.sh"
if [ "$missing" -eq 0 ] && [ "$found" -gt 100 ]; then
	passed=$((passed + 1))
	echo "ok: each of the $found host suites is covered by a pattern"
else
	failed=$((failed + 1))
	echo "FAIL: $missing of $found host suites are covered by no pattern" >&2
fi

echo "changed-jobs-test: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
