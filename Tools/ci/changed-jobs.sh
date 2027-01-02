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
#   suites  when a file changed that is not under Tests/probes/, or is a probe
#           that a build or a test reads: Tools/ci/doc-readers.sh finds those
#           in the tree (two host suites compile a probe, one compares with a
#           stored result), and Tests/probes/keymgr/ started the suites before
#           the probes were compiled here and still does.
#
# The workflow's own path filter has already decided that the run starts; this
# only divides it. When the changed files are not known (a run by hand, a new
# branch, a commit that is not there, an empty list) both are owed: more is
# run, never less.
#
# Environment: GITHUB_EVENT_NAME, GITHUB_OUTPUT, and
#   CHANGED_BASE, CHANGED_HEAD  the commits: for a push the head before and after,
#                               for a pull request its base and its head
#   CHANGED_FILES               for tests: a file with the changed paths, one a
#                               line, in place of asking git
#   CHANGED_ROOT                for tests: the tree to search for readers
set -euo pipefail

here=$(CDPATH="" cd -- "$(dirname -- "$0")" && pwd)
# shellcheck source=Tools/ci/doc-readers.sh
. "$here/doc-readers.sh"

answer() { # answer <suites> <probes> <why>
	echo "changed-jobs: suites=$1 probes=$2: $3"
	if [ -n "${GITHUB_OUTPUT:-}" ]; then
		{
			echo "suites=$1"
			echo "probes=$2"
		} >>"$GITHUB_OUTPUT"
	fi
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
	*) suites=true ;;
	esac
done <<<"$files"
answer "$suites" "$probes" "$why"
