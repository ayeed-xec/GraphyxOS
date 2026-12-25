#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# design-arm64-board.md D-7: the VIRTBOARD board maps kernel and kext text with
# BTI enforced, so every global function, which C, C++ or a kext can reach
# through a pointer, must start with a landing pad: `bti c`, `bti jc`, or
# pacibsp/paciasp (which are landing pads for calls). This checks each
# external symbol defined in an executable section of the given arm64
# Mach-O files (a kernel, a kext binary, an object or an archive) and fails,
# listing them, when any starts with something else.
#
#   check-bti.sh [--exempt LIST] FILE...
#
# LIST names symbols that are not function entries (exception vectors, reset
# entry points, test labels), one per line with its reason
# (Tools/ci/bti-exempt.txt); '#' starts a comment.
#
# Needs llvm-nm and llvm-objdump on PATH. Plain bash: no sed or awk
# (Tools/ci/check-host-tools.sh).
set -euo pipefail

declare -A skip=()
if [[ "${1:-}" == --exempt ]]; then
	while read -r name _; do
		[[ -z "$name" || "$name" == \#* ]] || skip[$name]=1
	done <"$2"
	shift 2
fi
[[ $# -gt 0 ]] || {
	echo "usage: check-bti.sh [--exempt LIST] FILE..." >&2
	exit 2
}

status=0
for file in "$@"; do
	[[ -f "$file" ]] || {
		echo "check-bti: no file $file" >&2
		exit 2
	}
	# External symbols in executable sections (-m prints the section:
	# __TEXT_EXEC,__text in a kernel, __TEXT,__text elsewhere).
	declare -A seen=() want=()
	count=0 exempt=0
	while read -r line; do
		[[ "$line" =~ \(__TEXT(_EXEC)?,__text\)\ external\ ([^ ]+)$ ]] || continue
		name=${BASH_REMATCH[2]}
		[[ -z "${seen[$name]:-}" ]] || continue
		seen[$name]=1
		count=$((count + 1))
		if [[ -n "${skip[$name]:-}" ]]; then
			exempt=$((exempt + 1))
		else
			want[$name]=1
		fi
	done < <(llvm-nm -m --defined-only "$file")
	# The first instruction after each wanted symbol's label.
	bad=()
	label=""
	while IFS= read -r line; do
		if [[ "$line" =~ ^\<(.+)\>:$ ]]; then
			label=${BASH_REMATCH[1]}
			continue
		fi
		[[ -n "$label" && "$line" =~ [^[:space:]] ]] || continue
		name=$label
		label=""
		[[ "${want[$name]:-}" == 1 ]] || continue
		want[$name]=2 # checked
		insn=${line#"${line%%[![:space:]]*}"}
		insn=${insn//$'\t'/ }
		[[ "$insn" =~ ^(bti\ +(c|jc)|pacibsp|paciasp)(\ |$) ]] || bad+=("$name: $insn")
	done < <(llvm-objdump -d --no-show-raw-insn --no-leading-addr "$file")
	unset seen want
	if [[ ${#bad[@]} -gt 0 ]]; then
		echo "check-bti: $file: ${#bad[@]} of $count global functions start without a landing pad:" >&2
		printf '  %s\n' "${bad[@]}" >&2
		status=1
	else
		echo "check-bti: $file: $count global functions, $exempt exempt, the rest start with a landing pad"
	fi
done
exit "$status"
