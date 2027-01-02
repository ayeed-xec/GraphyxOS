#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Say how much of ci.yml a run has to do (ADR-877): `mode=full`, or
# `mode=documents` for a branch whose whole difference from main is documents,
# or `mode=probes` when it is documents and probes that only a Mac runs
# (Tests/probes, which corecrypto.yml compiles on a Mac: ADR-875). A documents
# or probes run does the checks part of Tools/ci/gates.sh alone. The answer
# goes to GITHUB_OUTPUT with `skip`, the gates parts the run leaves out, as the
# JSON list of a matrix `exclude`, and with a line that says why.
#
# The answer is not `full` only when all of this holds:
#
#   - the run is the push of a branch wp/** of this repository;
#   - GitHub compares the commit with main, and the commit has all of main: the
#     difference is then what a fast-forward brings, the whole branch and never
#     the last push alone;
#   - the difference has files, fewer than GitHub's limit for one answer;
#   - each file is added or changed (not removed, not renamed), and is either
#     markdown in the documents folder or a file in the probes folder;
#   - no build and no test reads it: Tools/ci/doc-readers.sh finds the paths
#     that scripts, manifests and sources name, in the tree of this commit. Two
#     host suites compile a probe and one compares with a stored result: those
#     files are read, and a change to them is full.
#
# Whatever is unsure is full: more is run, never less.
#
# Environment: GITHUB_EVENT_NAME, GITHUB_REPOSITORY, GITHUB_REF, GITHUB_SHA and
# GITHUB_OUTPUT as Actions sets them, GH_TOKEN for gh, and for tests
#   MODE_FILES_FILE   the difference, `status path` a line, in place of asking
#   MODE_BEHIND       how many commits of main the commit lacks (with the above)
#   MODE_ROOT         the tree to search, in place of this checkout
#   MODE_WORKFLOW     the workflow file with the `part: [...]` line
set -euo pipefail

here=$(CDPATH="" cd -- "$(dirname -- "$0")" && pwd)
root=${MODE_ROOT:-$(CDPATH="" cd -- "$here/../.." && pwd)}
workflow=${MODE_WORKFLOW:-$root/.github/workflows/ci.yml}
# shellcheck source=Tools/ci/doc-readers.sh
. "$here/doc-readers.sh"
limit=300

# skip_list: the parts of the gates matrix but `checks`, as a JSON list.
skip_list() {
	local line part out='' first=1 list='^[[:space:]]*part:[[:space:]]*\[(.*)\][[:space:]]*$'
	while IFS= read -r line; do
		[[ $line =~ $list ]] || continue
		IFS=, read -r -a parts <<<"${BASH_REMATCH[1]}"
		for part in "${parts[@]}"; do
			read -r part <<<"$part"
			part=${part#\'}
			part=${part%\'}
			[ "$part" != checks ] || continue
			[ "$first" -eq 1 ] || out+=,
			first=0
			out+="{\"part\":\"$part\"}"
		done
		printf '[%s]\n' "$out"
		return 0
	done <"$workflow"
	return 1
}

answer() { # answer <full|documents|probes> <why>
	local skip='[]'
	if [ "$1" != full ]; then
		# Without the list of parts nothing can be left out.
		skip=$(skip_list) || {
			echo "run-mode: mode=full: $workflow has no 'part: [...]' line"
			[ -z "${GITHUB_OUTPUT:-}" ] || printf 'mode=full\nskip=[]\n' >>"$GITHUB_OUTPUT"
			exit 0
		}
	fi
	echo "run-mode: mode=$1: $2"
	[ -z "${GITHUB_OUTPUT:-}" ] || printf 'mode=%s\nskip=%s\n' "$1" "$skip" >>"$GITHUB_OUTPUT"
	exit 0
}

[ "${GITHUB_EVENT_NAME:-}" = push ] || answer full "a run by ${GITHUB_EVENT_NAME:-no event}"
case ${GITHUB_REF:-} in
refs/heads/wp/*) ;;
*) answer full "the run of ${GITHUB_REF:-no branch}" ;;
esac
sha=${GITHUB_SHA:?}

# The difference from main: `behind` and `status path` lines.
if [ -n "${MODE_FILES_FILE:-}" ]; then
	behind=${MODE_BEHIND:-0}
	files=$(<"$MODE_FILES_FILE")
else
	command -v gh >/dev/null 2>&1 || answer full "gh is missing, so the difference from main is unknown"
	reply=$(gh api -X GET "repos/${GITHUB_REPOSITORY:?}/compare/main...$sha" \
		--jq '"behind \(.behind_by)", (.files[] | "\(.status) \(.filename)")' 2>/dev/null) ||
		answer full "GitHub did not say how $sha differs from main"
	behind=''
	files=''
	while IFS= read -r line; do
		case $line in
		"behind "*) behind=${line#behind } ;;
		?*) files+=$line$'\n' ;;
		esac
	done <<<"$reply"
fi
[[ ${behind:-} =~ ^[0-9]+$ ]] || answer full "GitHub did not say whether $sha has all of main"
[ "$behind" -eq 0 ] || answer full "$sha lacks $behind commits of main, so its difference is not what a merge brings"

doc_use "$doc_docs"
doc_patterns_docs=$(doc_patterns "$root") || answer full "the search for readers of $doc_docs/ failed"
doc_use "$doc_probes"
doc_patterns_probes=$(doc_patterns "$root") || answer full "the search for readers of $doc_probes/ failed"
count=0
probes=0
while IFS= read -r line; do
	[ -n "$line" ] || continue
	count=$((count + 1))
	status=${line%% *}
	path=${line#* }
	case $status in
	added | modified) ;;
	*) answer full "$path is $status, not added or changed" ;;
	esac
	case $path in
	"$doc_docs"/*.md) DOC_PATTERNS=$doc_patterns_docs ;;
	"$doc_probes"/*)
		DOC_PATTERNS=$doc_patterns_probes
		probes=$((probes + 1))
		;;
	*) answer full "$path is neither a markdown file in $doc_docs/ nor a probe in $doc_probes/" ;;
	esac
	if doc_read "$path"; then
		answer full "$path is read by a build or a test (it is named as $doc_read_by)"
	fi
done <<<"$files"
[ "$count" -gt 0 ] || answer full "$sha does not differ from main"
[ "$count" -lt "$limit" ] || answer full "$count files differ, GitHub's limit for one answer"
[ "$probes" -eq 0 ] ||
	answer probes "all $count files that differ from main are documents and probes that no build and no test reads"
answer documents "all $count files that differ from main are documents that no build and no test reads"
