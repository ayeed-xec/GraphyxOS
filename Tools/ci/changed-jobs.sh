#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# corecrypto.yml also compiles the Mac probes (ADR-875), so `Tests/probes/**` is
# among the paths that start it. A change to probes alone must not run the host
# suites, and a change to the suites alone must not compile the probes. This says
# which of the two this run owes, from the files the push or pull request
# changed, as `suites=true|false` and `probes=true|false` in GITHUB_OUTPUT:
#
#   probes  when a file under Tests/probes/ changed;
#   suites  when a file changed that Tools/ci/host-suite-paths.txt names, or a probe
#           that a build or a test reads: Tools/ci/doc-readers.sh finds those
#           in the tree (two host suites compile a probe, one compares with a
#           stored result), and Tests/probes/keymgr/ started the suites before
#           the probes were compiled here and still does.
#
# For the push of a branch other than main the changed files are the branch's
# whole difference from main, as GitHub compares them, and not what the last
# push brought: a run of an earlier push may have been cancelled, and then this
# run owes what that one owed. A push to main and a pull request are compared
# with their own base.
#
# The workflow has no path filter (ADR-883): every push and pull request
# starts its plan job, and this alone decides. A file that is not a probe owes
# the suites when it meets a pattern of Tools/ci/host-suite-paths.txt; a run
# may owe neither. When the changed files are not known (a run by hand, a new
# branch, a commit that is not there, an empty list) both are owed: more is
# run, never less.
#
# Environment: GITHUB_EVENT_NAME, GITHUB_OUTPUT, and
#   CHANGED_BASE, CHANGED_HEAD  the commits: for a push the head before and after,
#                               for a pull request its base and its head
#   GITHUB_REF, GITHUB_REPOSITORY, GH_TOKEN   for the comparison with main
#   CHANGED_FILES               for tests: a file with the changed paths, one a
#                               line, in place of asking git
#   CHANGED_COMPARE             for tests: a file with GitHub's answer for the
#                               branch, one path a line, in place of asking it
#   CHANGED_ROOT                for tests: the tree to search for readers
set -euo pipefail

here=$(CDPATH="" cd -- "$(dirname -- "$0")" && pwd)
# shellcheck source=Tools/ci/doc-readers.sh
. "$here/doc-readers.sh"

answer() { # answer <suites> <probes> <why>
	local said
	echo "changed-jobs: suites=$1 probes=$2: $3"
	if [ -n "${GITHUB_OUTPUT:-}" ]; then
		{
			echo "suites=$1"
			echo "probes=$2"
		} >>"$GITHUB_OUTPUT"
	fi
	# The last line: what this run does and what it leaves out.
	case $1$2 in
	truetrue) said="this run does the host suites and compiles the Mac probes; it leaves out nothing" ;;
	truefalse) said="this run does the host suites; it leaves out the compile of the Mac probes, as no probe differs" ;;
	falsetrue) said="this run compiles the Mac probes; it leaves out the host suites, as no file of theirs differs" ;;
	*) said="this run does neither the host suites nor the compile of the Mac probes: no file of theirs differs" ;;
	esac
	echo "corecrypto plan: $said"
	[ -z "${GITHUB_STEP_SUMMARY:-}" ] || echo "$said ($3)." >>"$GITHUB_STEP_SUMMARY"
	exit 0
}

event=${GITHUB_EVENT_NAME:-}
case $event in
push | pull_request) ;;
*) answer true true "a run by ${event:-hand}" ;;
esac

if [ -n "${CHANGED_FILES:-}" ]; then
	[ -r "$CHANGED_FILES" ] || answer true true "the list of changed files cannot be read"
	files=$(<"$CHANGED_FILES")
elif [ "$event" = push ] && [ "${GITHUB_REF:-}" != refs/heads/main ]; then
	head=${CHANGED_HEAD:-}
	if [ -n "${CHANGED_COMPARE:-}" ]; then
		[ -r "$CHANGED_COMPARE" ] || answer true true "GitHub did not say how the branch differs from main"
		files=$(<"$CHANGED_COMPARE")
	else
		command -v gh >/dev/null 2>&1 || answer true true "gh is missing, so the difference from main is unknown"
		files=$(gh api -X GET "repos/${GITHUB_REPOSITORY:-}/compare/main...$head" \
			--jq '.files[].filename' 2>/dev/null) ||
			answer true true "GitHub did not say how ${head:-the head} differs from main"
	fi
	# GitHub names at most 300 files in one answer; with so many, some may be missing.
	count=0
	while IFS= read -r path; do
		[ -z "$path" ] || count=$((count + 1))
	done <<<"$files"
	[ "$count" -lt 300 ] || answer true true "$count files differ from main, GitHub's limit for one answer"
else
	base=${CHANGED_BASE:-}
	head=${CHANGED_HEAD:-}
	case $base in
	"" | 0000000000000000000000000000000000000000) answer true true "no commit to compare with" ;;
	esac
	git cat-file -e "$base^{commit}" 2>/dev/null || answer true true "the commit $base is not here"
	git cat-file -e "$head^{commit}" 2>/dev/null || answer true true "the commit ${head:-of the head} is not here"
	# A pull request changes what its head has and the common ancestor with its
	# base lacks; a push, what its commits changed.
	if [ "$event" = pull_request ]; then
		files=$(git diff --name-only "$base...$head") || answer true true "git could not compare $base and $head"
	else
		files=$(git diff --name-only "$base" "$head") || answer true true "git could not compare $base and $head"
	fi
fi
[ -n "$files" ] || answer true true "no changed file is known"

doc_use "$doc_probes"
DOC_PATTERNS=$(doc_patterns "${CHANGED_ROOT:-$(CDPATH="" cd -- "$here/../.." && pwd)}") ||
	answer true true "the search for readers of the probes failed"
suite_paths=()
while IFS= read -r pattern || [ -n "$pattern" ]; do
	case $pattern in "" | \#*) continue ;; esac
	suite_paths+=("$pattern")
done <"$here/host-suite-paths.txt" || answer true true "the list of the suites' paths cannot be read"
[ "${#suite_paths[@]}" -ne 0 ] || answer true true "the list of the suites' paths is empty"
suites=false
probes=false
why="by the changed files"
while IFS= read -r path; do
	[ -n "$path" ] || continue
	case $path in
	"$doc_probes"/*)
		probes=true
		if doc_read "$path"; then
			suites=true
			why="$path is read by a build or a test (it is named as $doc_read_by)"
		fi
		;;
	*)
		for pattern in "${suite_paths[@]}"; do
			# shellcheck disable=SC2254 # a pattern is meant
			case $path in
			$pattern)
				suites=true
				break
				;;
			esac
		done
		;;
	esac
done <<<"$files"
answer "$suites" "$probes" "$why"
