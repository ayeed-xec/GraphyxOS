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
#
# What the SDK of our version states (probe sdk/tbd) decides alone where it is
# recorded: those Macs run other versions, and programs are linked against the
# SDK. A .tbd file leaves a version out when it is 1.0.0.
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

# full <version>: with its three numbers, as the manifests write it
full()
{
	local a b c
	[ "$1" != unstated ] || set -- 1
	IFS=. read -r a b c <<<"$1"
	printf '%s.%s.%s\n' "$a" "${b:-0}" "${c:-0}"
}

wanted=$(<"$root/Tools/forge/deployment-version")
sdk_results=()
for result in "$root"/Tests/probes/results/*.txt; do
	! grep -q "^sdk version=$wanted .*match=yes\$" "$result" || sdk_results+=("$result")
done

checked=0
from_sdk=0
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
	stated=
	while IFS= read -r line; do
		if [[ $line =~ ^library\ name=([^[:space:]]+)\ file=own\ current=([0-9.]+|unstated)\ compatibility=([0-9.]+|unstated) ]] &&
			[ "${BASH_REMATCH[1]}" = "$name" ]; then
			pair="$(full "${BASH_REMATCH[2]}")/$(full "${BASH_REMATCH[3]}")"
			case " $stated " in *" $pair "*) ;; *) stated="$stated $pair" ;; esac
		fi
	done < <([ "${#sdk_results[@]}" -eq 0 ] || grep -hF -- "library name=$name file=own " "${sdk_results[@]}")
	if [ -n "$stated" ]; then
		pairs=$stated
		from_sdk=$((from_sdk + 1))
	fi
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
echo "manifest_versions: $checked manifests with records ($from_sdk from the SDK), $failed failed"
[ "$failed" -eq 0 ] && [ "$checked" -gt 0 ] || exit 1
echo "manifest_versions: every recorded version matches"
