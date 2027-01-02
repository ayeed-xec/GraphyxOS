#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# A library's versions in its manifest are versions a Mac recorded for its
# install name. The probe results hold the identity of every library a probe
# saw: current= and compatibility= beside an install-name= or a kind=id name=.
# A manifest whose install name has such records must carry one of the recorded
# pairs; a program that compares the version it runs with to the one it was
# linked against sees the difference otherwise.
set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)

# field <file> <name>: the first quoted value of `name = "..."`
field()
{
	local line
	while IFS= read -r line; do
		if [[ $line =~ ^[[:space:]]*$2[[:space:]]*=[[:space:]]*\"([^\"]*)\" ]]; then
			printf '%s\n' "${BASH_REMATCH[1]}"
			return
		fi
	done <"$1"
}

checked=0
failed=0
for manifest in "$root"/Manifests/*/manifest.toml; do
	name=$(field "$manifest" install_name)
	current=$(field "$manifest" current_version)
	compatibility=$(field "$manifest" compatibility_version)
	[ -n "$name" ] && [ -n "$current" ] || continue
	pairs=
	while IFS= read -r line; do
		if [[ $line =~ (install-name=|kind=id\ name=)([^[:space:]]+)\ current=([0-9.]+)\ compatibility=([0-9.]+) ]] &&
			[ "${BASH_REMATCH[2]}" = "$name" ]; then
			pair="${BASH_REMATCH[3]}/${BASH_REMATCH[4]}"
			case " $pairs " in *" $pair "*) ;; *) pairs="$pairs $pair" ;; esac
		fi
	done < <(grep -hF -- "$name current=" "$root"/Tests/probes/results/*.txt)
	[ -n "$pairs" ] || continue
	checked=$((checked + 1))
	case " $pairs " in
	*" $current/$compatibility "*) ;;
	*)
		failed=$((failed + 1))
		echo "FAIL: ${manifest#"$root"/} has $current/$compatibility; recorded for $name:$pairs"
		;;
	esac
done
echo "manifest_versions: $checked manifests with records, $failed failed"
[ "$failed" -eq 0 ] && [ "$checked" -gt 0 ] || exit 1
echo "manifest_versions: every recorded version matches"
