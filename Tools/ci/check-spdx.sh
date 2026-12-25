#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Every tracked file we own names an accepted licence with an SPDX identifier
# in its first two lines (SYSTEM-DESIGN.md 2.1, GAP-57). That is every tracked
# file outside the trees VENDORS pins, which keep their upstream headers and
# are fingerprinted by check-vendored-licenses.sh. Tools/ci/spdx-exempt.txt
# lists the files that may go without a header (ADR-37); one they have is
# judged all the same, and without one their first lines must not be a
# prohibited licence text. `forge audit license` reads the same files by the same
# rule (judge_owned in Tools/forge/src/license.rs).
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

if ! command -v git >/dev/null 2>&1; then
	echo "error: git is required for the SPDX gate but was not found." >&2
	exit 1
fi

# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"
# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"

exempt_txt=Tools/ci/spdx-exempt.txt
header_bytes=8192
header_lines=2
text_lines=40
status=0
missing=0

[ ! -f VENDORS ] || vendors_read VENDORS

# The list is read as audit.rs reads it; a line either reader would skip or
# take differently is an error here too. Membership is a '|path|' string and
# the state a parallel array, because bash 3.2 has no associative arrays.
exempt_order=()
exempt_state=()
exempt_all='|'
if [ -f "$exempt_txt" ]; then
	n=0
	while IFS= read -r line || [ -n "$line" ]; do
		n=$((n + 1))
		case $line in
		'' | '#'*) continue ;;
		esac
		p="/$line/"
		if [[ $line == *[[:space:]]* || $p == *//* || $p == */./* || $p == */../* ]]; then
			echo "error: $exempt_txt:$n: not a tree-relative path: $line" >&2
			exit 1
		fi
		exempt_order+=("$line")
		exempt_state+=(0)
		exempt_all+="$line|"
	done <"$exempt_txt"
fi

# exempt_mark <path>: record that a tracked file used its exemption.
exempt_mark() {
	local i
	for i in "${!exempt_order[@]}"; do
		[ "${exempt_order[i]}" != "$1" ] || {
			exempt_state[i]=1
			return 0
		}
	done
	return 1
}

vendored() {
	local path
	for path in "${vendor_paths[@]}"; do
		[[ $1 == "$path" || $1 == "$path"/* ]] && return 0
	done
	return 1
}

# judge <file> <exempt 0|1>: the rule of judge_owned in license.rs. Both read
# the first $header_bytes bytes and refuse a NUL there unless the file is
# exempt by name (ADR-131); `read -d '' -n` stops
# at a NUL, so a short read that did not reach the end of the file found one.
judge() {
	local file=$1 is_exempt=$2 head='' rest l1 l2 text i longer=0
	# Success means the read stopped before the end of the file: at a NUL or
	# after one byte more than the window.
	if IFS= read -r -d '' -n $((header_bytes + 1)) head <"$file"; then
		if [ "${#head}" -lt "$header_bytes" ]; then
			[ "$is_exempt" -eq 0 ] || return 0
			echo "error: $file: a NUL byte in the first $header_bytes bytes"
			return 1
		fi
		longer=1
	fi
	head=${head:0:header_bytes}
	l1=${head%%$'\n'*}
	l2=''
	rest=''
	if [[ $head == *$'\n'* ]]; then
		rest=${head#*$'\n'}
		l2=${rest%%$'\n'*}
	fi
	# Whether the head reaches two line ends, asked as two pattern tests. It
	# used to be counted with ${head//[!$'\n']/}, which bash 3.2 answers by
	# rewriting the string once per character: 28 s on one 8 KiB head.
	if [ "$longer" -eq 1 ]; then
		if [[ $head != *$'\n'* || $rest != *$'\n'* ]]; then
			echo "error: $file: the first $header_lines lines run past $header_bytes bytes"
			return 1
		fi
	fi
	if spdx_value "$l1" || spdx_value "$l2"; then
		licence_verdict "$file: SPDX licence" "$spdx_expr"
		return
	fi
	if [ "$is_exempt" -eq 0 ]; then
		echo "error: no SPDX licence identifier: $file"
		missing=$((missing + 1))
		return 1
	fi
	text=''
	i=0
	while [ "$i" -lt "$text_lines" ] && IFS= read -r l1; do
		text+=$l1$'\n'
		i=$((i + 1))
	done <<<"$head"
	if licence_text "$text"; then
		echo "error: $file: licence text names $licence_text_family"
		return 1
	fi
	return 0
}

# A new directory per run that is kept, not a temporary file removed on exit
# (AGENTS.md).
run_dir=${BUILD_DIR:-$root/build}/spdx
mkdir -p "$run_dir" && run_dir=$(mktemp -d "$run_dir/run.XXXXXX") || exit 1
list=$run_dir/ls-files
if ! git ls-files -z >"$list"; then
	echo "error: git ls-files failed; the SPDX gate cannot see the tracked files." >&2
	echo "SPDX gate: FAILED"
	exit 1
fi

while IFS= read -r -d '' file; do
	vendored "$file" && continue
	is_exempt=0
	case $exempt_all in
	*"|$file|"*)
		exempt_mark "$file"
		is_exempt=1
		;;
	esac
	judge "$file" "$is_exempt" || status=1
done <"$list"

for i in "${!exempt_order[@]}"; do
	if [ "${exempt_state[i]}" -eq 0 ]; then
		echo "error: $exempt_txt exempts ${exempt_order[i]}, which is not a tracked file" >&2
		status=1
	fi
done

if [ "$missing" -ne 0 ]; then
	echo "error: $missing file(s) we own lack an SPDX header." >&2
	echo "       add an 'SPDX-License-Identifier: BSD-2-Clause' line in the file's comment" >&2
	echo "       syntax (patches take the licence of the file they change) in the first" >&2
	echo "       two lines, or exempt the file in $exempt_txt with an ADR." >&2
fi

if [ "$status" -ne 0 ]; then
	echo "SPDX gate: FAILED"
	exit 1
fi
echo "SPDX gate: OK"
