#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Say which kind of ci run a commit had (ADR-877): `full`, `light` (documents
# only: the checks part of the gates alone, no boot test) or `none`. A merge
# script asks this before it takes a green commit for a fully tested one.
#
#   Tools/ci/run-kind.sh <commit>     prints one word; exit 0
#
# The answer comes from the commit's check runs: the job "light run: ..." of
# ci.yml succeeds in a documents run and is skipped in a full one. Without an
# answer from GitHub the script fails (exit 1) and prints nothing: the caller
# must not guess.
#
# Environment: GITHUB_REPOSITORY (or the origin of this checkout), GH_TOKEN for
# gh, and for tests KIND_CHECKS_FILE, the check runs as `conclusion<TAB>name`
# lines in place of asking.
set -euo pipefail

sha=${1:?usage: run-kind.sh <commit>}
marker='light run: documents only, the checks part alone'
gates='gates in the pinned image ('

if [ -n "${KIND_CHECKS_FILE:-}" ]; then
	checks=$(<"$KIND_CHECKS_FILE")
else
	repo=${GITHUB_REPOSITORY:-}
	if [ -z "$repo" ]; then
		url=$(git config --get remote.origin.url)
		url=${url%.git}
		repo=${url#*github.com[:/]}
		# A local proxy address has the repository as its last two parts.
		[[ $repo != */*/* ]] || repo=${repo#"${repo%/*/*}"/}
	fi
	checks=''
	page=1
	while :; do
		part=$(gh api -X GET "repos/$repo/commits/$sha/check-runs" -f per_page=100 -f page="$page" \
			--jq '.check_runs[] | [(.conclusion // "none"), .name] | @tsv') || exit 1
		[ -n "$part" ] || break
		checks+=$part$'\n'
		page=$((page + 1))
	done
fi

light=0
full=0
while IFS=$'\t' read -r conclusion name; do
	case $name in
	"$marker") [ "$conclusion" != success ] || light=1 ;;
	"$gates"*) [ "$name" = "${gates}checks)" ] || full=1 ;;
	esac
done <<<"$checks"
if [ "$full" -eq 1 ]; then
	echo full
elif [ "$light" -eq 1 ]; then
	echo light
else
	echo none
fi
