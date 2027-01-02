#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The text of a serial log, with every line of a program in one piece.
#
#   serial-text.sh SERIAL.LOG >SERIAL.TXT
#
# A program that writes a line to /dev/console holds the terminal until all of
# it is out, so lines of two programs never mix. The kernel's own messages do not
# pass the terminal. xnu gives a terminal's output to the console in pieces, at
# most 100 bytes of a write (ttwrite) and then at most 80 (kmoutput), and only a
# piece is kept whole (console_write). A message that another processor prints at
# that moment lands between two pieces:
#
#   [E] launchd: a line longer than one pishared_region: 0x1 [7(sh)] check_np...
#   ece
#
# The ends of the lines tell the two writers apart: the terminal and the console
# each add a carriage return, so a program's line ends in two and a message of
# the kernel in one. So a line with one return that ends in a whole message of
# the kernel, and has text before it, was cut there. The message gets a line of
# its own, and the text goes in front of the rest of its line.
#
# Nothing is dropped, added or guessed: a message that is not in the list below
# stays where it is.
set -euo pipefail
export LC_ALL=C

[[ $# -eq 1 && -r "$1" ]] || {
	echo "usage: serial-text.sh SERIAL.LOG" >&2
	exit 2
}

# The messages the kernel prints while programs run, each from its first
# character to its last. %p and %llx give 0x and digits.
hex='0x[0-9a-f]+'
messages="shared_region: $hex \[[0-9]+\([^()]*\)\] check_np\($hex\) vm_shared_region_start_address\(\) returned $hex"
messages+="|Image4: cdhash [0-9a-f]{40} is in the static trust cache: platform binary"
messages+="|Failed to send exception EXC_CORPSE_NOTIFY\. error code: [0-9]+ for pid [0-9]+"
messages+="|ERROR: \[[^][]*:[0-9]+\] (EXC_GUARD AST|FATAL exception): [a-z]+=$hex [a-z]+=$hex [a-z]+=$hex [a-z]+=$hex( [a-z]+=$hex)?"
messages+="|\[[^][]*: killed\] exiting with signal [0-9]+, force exiting the process"
messages+="|Process\[[0-9]+\] crashed: .*\. Too many corpses being created\."
messages+="|Process\[[0-9]+\] has been terminated before it could be converted to a corpse\."
messages+="|Process\[[0-9]+\] was destined to be corpse\. But corpse is disabled by config\."
whole="^($messages)\$"
cut="^(.*[^[:space:]].*)($messages)\$"

return=$'\r'
held='' mended=0
while IFS= read -r line || [[ -n "$line" ]]; do
	if [[ "$line" != *"$return" || "$line" == *"$return$return" ]]; then
		# The end of a program's line, and of one that was cut.
		line=$held$line
		held=''
	elif [[ -n "$held" && "$held" == *"$return" && "$line" == "$return" ]]; then
		# Cut between the return and the newline: this is the newline.
		line=$held
		held=''
	elif [[ "${line%"$return"}" =~ $whole ]]; then
		:
	elif [[ "${line%"$return"}" =~ $cut ]]; then
		held+=${BASH_REMATCH[1]}
		line=${BASH_REMATCH[2]}
		mended=$((mended + 1))
	fi
	printf '%s\n' "${line//"$return"/}"
done < <(tr -d '\000' <"$1")
[[ -z "$held" ]] || printf '%s\n' "${held//"$return"/}"
[[ "$mended" -eq 0 ]] || echo "serial-text: $1: $mended lines were cut by a message of the kernel" >&2
