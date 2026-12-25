#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The licence rule of the tree, for the shell gates. It is sourced, never run:
#
#   root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
#   . "$root/Tools/ci/licence-policy.sh"
#
# The lists live in Tools/ci/licence-policy.txt, which `forge audit license` reads
# too, and no id is spelled here, so a gate and the audit cannot disagree about
# what is acceptable (GAP-56). The caller sets `root` before sourcing this file.
# shellcheck disable=SC2154 # `root` comes from the gate that sources this file.

# Case folding below must be ASCII, as it is in license.rs: under a UTF-8
# locale `tr A-Z a-z` would fold nothing beyond ASCII, and a locale-aware
# fold of `İ` to `i` would let `MİT` pass as MIT.
export LC_ALL=C

# ascii_lower <s> / ascii_upper <s>: fold ASCII letters only, in pure bash —
# bash 3.2, which macOS still ships as /bin/bash, has no ${x,,}, no ${x^^} and
# no `declare -l`, and one tr process per file is tens of thousands of forks a
# gate. The 26 letters are unique in the table, so the prefix before a hit is
# its index.
licence_fold_uc=ABCDEFGHIJKLMNOPQRSTUVWXYZ
licence_fold_lc=abcdefghijklmnopqrstuvwxyz
ascii_lower() {
	local s=$1 out='' c i pre
	for ((i = 0; i < ${#s}; i++)); do
		c=${s:i:1}
		case $licence_fold_uc in
		*"$c"*)
			pre=${licence_fold_uc%%"$c"*}
			c=${licence_fold_lc:${#pre}:1}
			;;
		esac
		out+=$c
	done
	printf '%s' "$out"
}
ascii_upper() {
	local s=$1 out='' c i pre
	for ((i = 0; i < ${#s}; i++)); do
		c=${s:i:1}
		case $licence_fold_lc in
		*"$c"*)
			pre=${licence_fold_lc%%"$c"*}
			c=${licence_fold_uc:${#pre}:1}
			;;
		esac
		out+=$c
	done
	printf '%s' "$out"
}

licence_policy_txt="$root/Tools/ci/licence-policy.txt"
licence_policy_allow=''
licence_policy_prohibit=''
licence_policy_exception=''
licence_prohibit_folded=''
if [ ! -r "$licence_policy_txt" ]; then
	echo "error: cannot read $licence_policy_txt; the gate cannot judge a licence" >&2
	exit 1
fi
licence_policy_text_family=()
licence_policy_text_phrase=()
# The file is read exactly as license.rs reads it: a line is blank, a comment
# starting in column one, `<kind> <id>` with one space and nothing after, or
# `text <family> <phrase>` whose phrase is words separated by single spaces.
# Anything else is an error, so an indented or annotated line cannot mean one
# thing here and another in forge.
licence_lineno=0
while IFS= read -r line || [ -n "$line" ]; do
	licence_lineno=$((licence_lineno + 1))
	case $line in
	'' | '#'*) continue ;;
	esac
	if [[ $line == 'text '* ]]; then
		if ! [[ $line =~ ^text\ ([^[:space:]#]+)\ ([^[:space:]#]+(\ [^[:space:]#]+)*)$ ]]; then
			echo "error: $licence_policy_txt:$licence_lineno: cannot read: $line" >&2
			exit 1
		fi
		licence_policy_text_family+=("${BASH_REMATCH[1]}")
		licence_policy_text_phrase+=("${BASH_REMATCH[2]}")
		continue
	fi
	if ! [[ $line =~ ^(allow|prohibit|exception)\ ([^[:space:]#]+)$ ]]; then
		echo "error: $licence_policy_txt:$licence_lineno: cannot read: $line" >&2
		exit 1
	fi
	case ${BASH_REMATCH[1]} in
	allow) licence_policy_allow+=" ${BASH_REMATCH[2]}" ;;
	prohibit) licence_policy_prohibit+=" ${BASH_REMATCH[2]}" ;;
	exception) licence_policy_exception+=" ${BASH_REMATCH[2]}" ;;
	esac
done <"$licence_policy_txt"
if [ -z "$licence_policy_allow" ] || [ -z "$licence_policy_prohibit" ]; then
	echo "error: $licence_policy_txt lists no allow or no prohibit id" >&2
	exit 1
fi
for family in "${licence_policy_text_family[@]}"; do
	case " $licence_policy_prohibit " in
	*" $family "*) ;;
	*)
		echo "error: $licence_policy_txt: text family $family is not a prohibit entry" >&2
		exit 1
		;;
	esac
done
# Folded once here, not once per token in copyleft: it is the hottest fold
# in the SPDX gate, and folding it per call was one pass over the list for
# every token of every file.
licence_prohibit_folded=$(ascii_lower "$licence_policy_prohibit")

# listed <list> <id>: an exact id from one list, either case. Callers pass only
# tokens that passed licence_id, so the id is never empty.
listed() {
	case " $(ascii_lower "$1") " in
	*" $(ascii_lower "$2") "*) return 0 ;;
	esac
	return 1
}

# copyleft <id>: whether the id names a prohibited family, matched as
# license.rs's prohibited() matches it. Case is ignored. A family counts where
# it starts the id or follows a character that is not a letter, and is followed
# by the end, a character that is not a letter, or a `v` not followed by a
# letter: GPL-2.0-only, GPL_2.0, GPLv2, GPL2, LGPLv2.1+, GNU-GPL-2.0 and
# LicenseRef-GPL-2.0 are GPL-family; GPLish, GPLvanity and xGPL are not.
copyleft() {
	local id
	id=$(ascii_lower "$1")
	local family rest head after
	for family in $licence_prohibit_folded; do
		# `head` is all of the id before this occurrence, not just what follows
		# the last one, so GPLGPL-2.0 sees the letter before its second GPL.
		rest=$id
		head=''
		while [[ $rest == *"$family"* ]]; do
			head+=${rest%%"$family"*}
			after=${rest#*"$family"}
			if [ -z "$head" ] || [[ $head == *[!a-z] ]]; then
				case $after in
				'' | [!a-z]* | v | v[!a-z]*) return 0 ;;
				esac
			fi
			head+=$family
			rest=$after
		done
	done
	return 1
}

# SPDX expression evaluation, after the copyleft scan has passed: OR passes on
# one accepted branch, AND needs all of them, WITH needs its base licence and
# a listed exception, and parentheses bind. An expression that does not parse
# to its last token is refused whole (`licence_malformed`): a reader that
# stopped early would judge `MIT SSPL-1.0` or `MIT or SSPL-1.0` by its first id
# alone. The tokens and the cursor are global because the levels of the
# grammar call each other; `licence_val` carries the answer up and
# `licence_bad` names the first refused id.
licence_toks=()
licence_pos=0
licence_val=0
licence_bad=''
licence_malformed=0

# licence_id <token>: whether the token can stand where an id goes.
licence_id() {
	case $1 in
	'' | AND | OR | WITH | '(' | ')') return 1 ;;
	esac
	return 0
}

licence_refuse() {
	licence_val=0
	[ -n "$licence_bad" ] || licence_bad=$1
}

licence_atom() {
	local tok=${licence_toks[licence_pos]:-}
	licence_val=1
	if [ "$tok" = '(' ]; then
		licence_pos=$((licence_pos + 1))
		licence_or
		if [ "${licence_toks[licence_pos]:-}" = ')' ]; then
			licence_pos=$((licence_pos + 1))
		else
			licence_malformed=1
		fi
	elif licence_id "$tok"; then
		licence_pos=$((licence_pos + 1))
		listed "$licence_policy_allow" "$tok" || licence_refuse "$tok"
	else
		licence_malformed=1
		licence_val=0
		return 0
	fi
	# `Apache-2.0 WITH LLVM-exception`: the exception adds permission, so the
	# base licence decides, but only an exception the policy lists is read.
	if [ "${licence_toks[licence_pos]:-}" = WITH ]; then
		tok=${licence_toks[licence_pos + 1]:-}
		licence_pos=$((licence_pos + 2))
		if ! licence_id "$tok"; then
			licence_malformed=1
		elif ! listed "$licence_policy_exception" "$tok"; then
			licence_refuse "$tok"
		fi
	fi
}

licence_and() {
	local all=1
	licence_atom
	[ "$licence_val" -eq 1 ] || all=0
	while [ "${licence_toks[licence_pos]:-}" = AND ]; do
		licence_pos=$((licence_pos + 1))
		licence_atom
		[ "$licence_val" -eq 1 ] || all=0
	done
	licence_val=$all
}

licence_or() {
	local any=0
	licence_and
	[ "$licence_val" -eq 0 ] || any=1
	while [ "${licence_toks[licence_pos]:-}" = OR ]; do
		licence_pos=$((licence_pos + 1))
		licence_and
		[ "$licence_val" -eq 0 ] || any=1
	done
	licence_val=$any
}

# licence_verdict <who> <expression>: judge an SPDX expression and report on
# stderr. <who> is the subject of the sentence, e.g. "serde v1.0.229 is
# licensed" or "Kernel/xnu: licence". A copyleft id refuses the expression
# before the operators are read, so `MIT OR GPL-2.0` fails like `GPL-2.0`
# (ADR-33); OR otherwise only lets the reader take an accepted branch.
licence_verdict() {
	local who=$1 expr=$2 tok
	# Legacy `MIT/Apache-2.0` is an OR, and parentheses get their own tokens.
	# A newline separates tokens as it does in license.rs; `read` would stop
	# at it and judge the first line alone.
	expr=${expr//$'\n'/ }
	expr=${expr//\// OR }
	expr=${expr//\(/ ( }
	expr=${expr//\)/ ) }
	licence_toks=()
	IFS=$' \t\r\n' builtin read -r -a licence_toks <<<"$expr"
	if [ "${#licence_toks[@]}" -eq 0 ]; then
		echo "error: $who '$2'; the expression names no licence" >&2
		return 1
	fi
	for tok in "${licence_toks[@]}"; do
		if copyleft "$tok"; then
			echo "error: $who '$2'; '$tok' is prohibited (SYSTEM-DESIGN.md 2.1)" >&2
			return 1
		fi
	done
	licence_pos=0
	licence_val=0
	licence_bad=''
	licence_malformed=0
	licence_or
	if [ "$licence_malformed" -eq 1 ] || [ "$licence_pos" -lt "${#licence_toks[@]}" ]; then
		echo "error: $who '$2'; not a well-formed SPDX expression" >&2
		return 1
	fi
	if [ "$licence_val" -eq 0 ]; then
		echo "error: $who '$2'; '$licence_bad' is not on the ADR-24 list" >&2
		return 1
	fi
	return 0
}

# spdx_value <line>: whether the line holds an SPDX tag, in any case, and if so
# sets `spdx_expr` to the rest of the line as spdx_in_line in license.rs reads
# it: whitespace, `*` and `/` dropped from both ends and a closing `-->`
# removed, until neither is left. An empty rest is no header.
spdx_tag='SPDX-License-Identifier:'
spdx_tag_folded=$(ascii_lower "$spdx_tag")
spdx_expr=''
spdx_value() {
	local lower head
	lower=$(ascii_lower "$1")
	[[ $lower == *"$spdx_tag_folded"* ]] || return 1
	head=${lower%%"$spdx_tag_folded"*}
	spdx_expr=${1:${#head}+${#spdx_tag}}
	while :; do
		spdx_expr=${spdx_expr#"${spdx_expr%%[!*/[:space:]]*}"}
		spdx_expr=${spdx_expr%"${spdx_expr##*[!*/[:space:]]}"}
		case $spdx_expr in
		*'-->') spdx_expr=${spdx_expr%'-->'} ;;
		*) break ;;
		esac
	done
	[ -n "$spdx_expr" ]
}

# licence_text <text>: whether the text names a prohibited family by one of the
# policy's phrases, compared in ASCII upper case as prohibited_text in
# license.rs compares it. `licence_text_family` lists every family found, in
# policy order and each once, as forge lists them.
licence_text_family=''
# shellcheck disable=SC2034 # the families are for the caller to report
licence_text() {
	local upper i family
	upper=$(ascii_upper "$1")
	licence_text_family=''
	for i in "${!licence_policy_text_phrase[@]}"; do
		family=${licence_policy_text_family[i]}
		[[ $upper == *"$(ascii_upper "${licence_policy_text_phrase[i]}")"* ]] || continue
		case ", $licence_text_family, " in
		*", $family, "*) ;;
		*) licence_text_family+=${licence_text_family:+, }$family ;;
		esac
	done
	[ -n "$licence_text_family" ]
}

# licence_scan_tree <dir> [<pruned>...]: every file under <dir>, .git and the
# given tree-relative pruned paths aside (whether one is present is forge vendors
# check's question, and the fingerprint skips them too), that holds a
# policy phrase (licence_text) or an SPDX header naming a prohibited family,
# reported on stderr one per line. Returns 1 if there is one. A vendored tree
# is judged whole: no prohibited text anywhere in it, documentation and build
# scripts included. A phrase may run across lines and comment markers, as in
# "GNU General\n# Public License": each file is read as one record and the
# words of a phrase may be parted by anything that is not a letter or digit.
licence_scan_tree() {
	local dir=$1 args=() phrase word words i families='' f hit named status=0 files=()
	local -A pruned_path=()
	shift
	for f in "$@"; do
		pruned_path[$f]=1
	done
	for phrase in "${licence_policy_text_phrase[@]}"; do
		read -r -a words <<<"$phrase"
		hit=''
		for word in "${words[@]}"; do
			hit+=${hit:+'[^[:alnum:]]+'}${word//[^[:alnum:]]/'[^[:alnum:]]'}
		done
		args+=("$hit")
	done
	licence_scan_files files "$dir" -z -E "${args[@]/#/-e}" || return 1
	for f in "${files[@]}"; do
		[ -z "${pruned_path[${f#"$dir"/}]:-}" ] || continue
		# Every family the file names, in policy order and each once, as
		# licence_text reports them.
		named=''
		for i in "${!args[@]}"; do
			grep -qizE -e "${args[i]}" -- "$f" || continue
			case ", $named, " in
			*", ${licence_policy_text_family[i]}, "*) ;;
			*) named+=${named:+, }${licence_policy_text_family[i]} ;;
			esac
		done
		echo "error: ${f#"$root"/}: licence text names $named" >&2
		status=1
	done

	# Only headers that spell a family somewhere are read; copyleft() then
	# decides as it does in licence_verdict, so GPLish stays an ordinary id.
	for word in ${licence_policy_prohibit}; do
		families+=${families:+|}$word
	done
	licence_scan_files files "$dir" -E -e "SPDX-License-Identifier:.*($families)" || return 1
	for f in "${files[@]}"; do
		[ -z "${pruned_path[${f#"$dir"/}]:-}" ] || continue
		while IFS= read -r hit; do
			spdx_value "$hit" || continue
			hit=${spdx_expr//\// }
			hit=${hit//[()]/ }
			for word in $hit; do
				if copyleft "$word"; then
					echo "error: ${f#"$root"/}: SPDX header names '$word'" >&2
					status=1
					break
				fi
			done
		done < <(grep -io -- 'SPDX-License-Identifier:.*' "$f")
	done
	return "$status"
}

# licence_scan_files <array> <dir> <grep options>...: set <array> to the text
# files under <dir> that match, case ignored, read NUL-separated so that any
# file name survives.
licence_scan_files() {
	local -n into=$1
	local dir=$2 rc
	shift 2
	into=()
	# shellcheck disable=SC2034 # `into` names the caller's array
	mapfile -d '' -t into < <(grep -rIliZ --exclude-dir=.git "$@" -- "$dir")
	wait "$!"
	rc=$?
	if [ "$rc" -gt 1 ]; then
		echo "error: cannot scan $dir for licence text" >&2
		return 1
	fi
	return 0
}
