#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Check the tag every vendored Apple tree is pinned at against the tag the
# macOS 26 distribution names for that project. VENDORS is the pin; the
# distribution's release.json is the expectation. Reads release.json from
# github.com/apple-oss-distributions/distribution-macOS at the release tag, so
# it needs the network; it is a fetch tool, not a gate.
#
# DISTRIBUTION_TAG overrides the release (default macos-265, macOS 26.5, the
# release that names xnu-12377.121.6). A tree whose upstream is not an
# apple-oss-distributions repository (llvm, byacc, swift-corelibs-libdispatch)
# is listed as outside this release and not compared.
set -uo pipefail

dist=${DISTRIBUTION_TAG:-macos-265}
root=$(cd -- "$(dirname -- "$0")/../.." && pwd) || exit 1
vendors=$root/VENDORS
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

if [ ! -f "$vendors" ]; then
	echo "error: $vendors is missing" >&2
	exit 1
fi

url=https://raw.githubusercontent.com/apple-oss-distributions/distribution-macOS/$dist/release.json
if ! curl -fsSL "$url" -o "$tmp/release.json"; then
	echo "error: cannot fetch $url" >&2
	exit 1
fi

# release.json is one object per project, its "project" line followed by its
# "tag" line; the pair is recorded in order.
projects=()
tags=()
proj=''
while IFS= read -r line || [ -n "$line" ]; do
	case $line in
	*'"project":'*)
		proj=${line#*'"project": "'}
		proj=${proj%,}
		proj=${proj%'"'}
		;;
	*'"tag":'*)
		if [ -n "$proj" ]; then
			tag=${line#*'"tag": "'}
			tag=${tag%,}
			tag=${tag%'"'}
			projects[${#projects[@]}]=$proj
			tags[${#tags[@]}]=$tag
			proj=''
		fi
		;;
	esac
done <"$tmp/release.json"

if [ ${#projects[@]} -eq 0 ]; then
	echo "error: $url names no projects" >&2
	exit 1
fi

lookup() {
	local i=0
	while [ "$i" -lt "${#projects[@]}" ]; do
		if [ "${projects[$i]}" = "$1" ]; then
			printf '%s' "${tags[$i]}"
			return 0
		fi
		i=$((i + 1))
	done
	return 1
}

rows=()
pinned=0
matched=0
mismatched=0
outside=0

emit() {
	local name=$1 upstream=$2 vtag=$3 project want result
	pinned=$((pinned + 1))
	case $upstream in
	https://github.com/apple-oss-distributions/*)
		project=${upstream##*/}
		if want=$(lookup "$project"); then
			if [ "$want" = "$vtag" ]; then
				result=ok
				matched=$((matched + 1))
			else
				result=MISMATCH
				mismatched=$((mismatched + 1))
			fi
		else
			want='-'
			result='not in this release'
			outside=$((outside + 1))
		fi
		;;
	*)
		project=${upstream##*/}
		want='-'
		result='outside this release'
		outside=$((outside + 1))
		;;
	esac
	rows[${#rows[@]}]=$(printf '%-16s %-28s %-28s %s' "$name" "$vtag" "$want" "$result")
}

name=''
upstream=''
vtag=''
while IFS= read -r line || [ -n "$line" ]; do
	case $line in
	'[[vendor]]')
		name=''
		upstream=''
		vtag=''
		;;
	name*)
		name=${line#*= }
		name=${name#\"}
		name=${name%\"}
		;;
	upstream*)
		upstream=${line#*= }
		upstream=${upstream#\"}
		upstream=${upstream%\"}
		;;
	tag*)
		vtag=${line#*= }
		vtag=${vtag#\"}
		vtag=${vtag%\"}
		if [ -n "$name" ] && [ -n "$upstream" ]; then
			emit "$name" "$upstream" "$vtag"
		fi
		;;
	esac
done <"$vendors"

printf 'distribution: %s\n\n' "$dist"
printf '%-16s %-28s %-28s %s\n' component pinned release result
for row in "${rows[@]}"; do
	printf '%s\n' "$row"
done
printf '\n%d pinned, %d match the release, %d outside it, %d mismatched\n' \
	"$pinned" "$matched" "$outside" "$mismatched"

[ "$mismatched" -eq 0 ]
