#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The shell reader of Tests/**/test.toml. It is sourced, never run:
#
#   . "$root/Tools/ci/testspec.sh"
#   testspec_read Tests/tools/test.toml    # sets spec_name, spec_kind, ...
#
# forge parses these files as TOML into its Spec (S01). This reader takes the
# TOML a spec can hold on one line per key: comments, blank lines and
# `key = value`, where the value is a basic string ("…" with the \" \\ \t \n
# \r escapes), a literal string ('…'), an integer or an array of strings,
# each optionally followed by a comment. Anything else — a table, a quoted or
# dotted key, a multi-line string, another escape, an unknown or repeated key
# — is an error naming the file and line, so no spec forge runs can be read here
# as one it does not. The gates are shell, and CPython is not build tooling
# outside LLVM and Swift (SYSTEM-DESIGN.md 2.2), so tomllib is not an option.
#
# After testspec_read: spec_name, spec_kind, spec_run, and spec_run_line, the
# line `run` is set on (0 when it is not).
# shellcheck disable=SC2034 # the spec_* values are for the sourcing script

testspec_die() {
	echo "error: $*" >&2
	exit 1
}

# testspec_string <file:line> <raw>: decode one basic or literal string that
# makes up all of <raw> (a trailing comment aside) into $string_value; the
# unread remainder goes into $string_rest.
testspec_string() {
	local at=$1 raw=$2 decoded='' c
	case $raw in
	\"\"\"* | "'''"*) testspec_die "$at: multi-line strings are not read here" ;;
	\'*)
		[[ $raw =~ ^\'([^\']*)\'(.*)$ ]] || testspec_die "$at: unterminated literal string"
		string_value=${BASH_REMATCH[1]}
		string_rest=${BASH_REMATCH[2]}
		return 0
		;;
	\"*) raw=${raw:1} ;;
	*) testspec_die "$at: not a string: $raw" ;;
	esac
	while [ -n "$raw" ]; do
		c=${raw:0:1}
		raw=${raw:1}
		case $c in
		\") string_value=$decoded string_rest=$raw && return 0 ;;
		\\)
			c=${raw:0:1}
			raw=${raw:1}
			case $c in
			\" | \\) decoded+=$c ;;
			t) decoded+=$'\t' ;;
			n) decoded+=$'\n' ;;
			r) decoded+=$'\r' ;;
			*) testspec_die "$at: escape \\$c is not read here" ;;
			esac
			;;
		*) decoded+=$c ;;
		esac
	done
	testspec_die "$at: unterminated string"
}

# testspec_end <file:line> <rest>: only blanks and a comment may follow a value.
testspec_end() {
	[[ $2 =~ ^[[:space:]]*(#.*)?$ ]] || testspec_die "$1: text after the value: $2"
}

testspec_read() {
	local file=$1 line lineno=0 key raw at seen=' '
	spec_name='' spec_kind='' spec_run='' spec_run_line=0
	[ -r "$file" ] || testspec_die "cannot read $file"
	while IFS= read -r line || [ -n "$line" ]; do
		lineno=$((lineno + 1))
		at=$file:$lineno
		[[ $line =~ ^[[:space:]]*(#.*)?$ ]] && continue
		[[ $line =~ ^[[:space:]]*([A-Za-z0-9_-]+)[[:space:]]*=[[:space:]]*(.*)$ ]] ||
			testspec_die "$at: not a key = value line: $line"
		key=${BASH_REMATCH[1]}
		raw=${BASH_REMATCH[2]}
		case $seen in
		*" $key "*) testspec_die "$at: $key is set twice" ;;
		esac
		seen+="$key "
		case $key in
		name | kind | run | expect)
			testspec_string "$at" "$raw"
			testspec_end "$at" "$string_rest"
			case $key in
			name) spec_name=$string_value ;;
			kind) spec_kind=$string_value ;;
			run) spec_run=$string_value spec_run_line=$lineno ;;
			esac
			;;
		timeout)
			[[ $raw =~ ^[0-9]+(.*)$ ]] || testspec_die "$at: timeout is an integer"
			testspec_end "$at" "${BASH_REMATCH[1]}"
			;;
		arches)
			[[ $raw == \[* ]] || testspec_die "$at: arches is an array of strings"
			raw=${raw:1}
			while :; do
				[[ $raw =~ ^[[:space:]]*(.*)$ ]] && raw=${BASH_REMATCH[1]}
				case $raw in
				\]*) break ;;
				esac
				testspec_string "$at" "$raw"
				raw=$string_rest
				[[ $raw =~ ^[[:space:]]*,(.*)$ ]] && raw=${BASH_REMATCH[1]} && continue
				[[ $raw =~ ^[[:space:]]*(\].*)$ ]] && raw=${BASH_REMATCH[1]} && break
				testspec_die "$at: cannot read the arches array"
			done
			testspec_end "$at" "${raw:1}"
			;;
		*) testspec_die "$at: unknown key $key" ;;
		esac
	done <"$file"
	if [ -n "$spec_kind" ] && [ -z "$spec_name" ]; then
		testspec_die "$file: a test with a kind has no name"
	fi
	return 0
}

# testspec_names <kind to leave out> <test.toml>...: the name of every test
# whose kind is set and is not the one given, one per line. A file with no
# kind is a schema fixture, which forge test skips as well.
testspec_names() {
	local skip=$1 file
	shift
	for file in "$@"; do
		testspec_read "$file"
		if [ -n "$spec_kind" ] && [ "$spec_kind" != "$skip" ]; then
			printf '%s\n' "$spec_name"
		fi
	done
}
