#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Every source file of a vendored tree must have a licence (ADR-620).
# check-vendored-licenses.sh fingerprints the licence texts and headers that
# exist and refuses the prohibited ones; this gate finds what is missing:
#
#   notice   a source file without a licence notice, in a tree without a licence
#            file at its root. Such a file is accepted only by a reviewed entry.
#   wording  a file that calls itself confidential, proprietary or an unpublished
#            work, or that limits its use to an agreement or to research. It
#            needs a reviewed entry even where a licence file covers its tree.
#
# The reviewed entries are in Tools/ci/licence-notices.txt, which describes them.
# Tools/ci/licence-baseline.txt names the files without a notice that were in the
# repository when the gate was made and that the owner decided to keep.
# An entry that no longer fits the tree fails the gate, so a new version of a
# tree is reviewed again. A tree with `fetch = true` is not in the repository
# and is not read here.
#
# --list prints, instead of judging, every tree without a licence file at its
# root and every finding, whether an entry accepts it or not.
#
# usage: check-licence-notices.sh [--list]
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

die() {
	echo "error: $*" >&2
	exit 1
}

list=0
if [ "$#" -gt 0 ]; then
	if [ "$#" -ne 1 ] || [ "$1" != --list ]; then
		echo "usage: $0 [--list]" >&2
		exit 2
	fi
	list=1
fi
[ "${BASH_VERSINFO[0]:-0}" -ge 4 ] || die "bash 4 or newer is required for the licence notice gate"
command -v sha256sum >/dev/null 2>&1 || die "sha256sum is required for the licence notice gate"

# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"
export LC_ALL=C

reviewed=Tools/ci/licence-notices.txt
baseline=Tools/ci/licence-baseline.txt
status=0
fail() {
	echo "error: $*" >&2
	status=1
}

# --- what is read ----------------------------------------------------------

# The files a compiler, an assembler, a generator or an interpreter reads. A
# build description, a document or a data file needs no notice of its own.
source_globs=(
	'*.c' '*.cc' '*.cp' '*.cpp' '*.cxx' '*.c++' '*.m' '*.mm' '*.h' '*.hh' '*.hp' '*.hpp'
	'*.hxx' '*.inc' '*.inl' '*.ipp' '*.tcc' '*.def' '*.defs' '*.iig' '*.s' '*.asm' '*.S'
	'*.swift' '*.rs' '*.go' '*.d' '*.y' '*.l' '*.js' '*.py' '*.pl' '*.pm' '*.rb' '*.sh'
	'*.ksh' '*.csh' '*.tcl' '*.lua' '*.java' '*.ada' '*.adb' '*.ads' '*.pas' '*.cs' '*.vb'
	'*.modulemap' '*.apinotes' '*.gyb' '*.td' '*.tbl' '*.bash' '*.zsh' '*.awk'
	'*.m4' '*.proto' '*.pch'
)
# The case of the extension does not matter: *.c becomes *.[cC].
include=()
for glob in "${source_globs[@]}"; do
	any=
	while IFS= read -r -n 1 char; do
		if [[ $char == [[:alpha:]] ]]; then
			any+="[${char,,}${char^^}]"
		else
			any+=$char
		fi
	done <<<"$glob"
	include+=("--include=$any")
done

# phrase_regex <phrase>: its words may be parted by anything that is not a
# letter or a digit, so a phrase is found across lines and comment markers.
phrase_regex() {
	local word words
	read -r -a words <<<"$1"
	regex=''
	for word in "${words[@]}"; do
		regex+=${regex:+'[^[:alnum:]]+'}$word
	done
}

# What counts as a licence notice: words that grant something, or that say
# where the grant is. A copyright line alone grants nothing.
notices=()
while IFS= read -r line; do
	phrase_regex "$line"
	notices+=(-e "$regex")
done <<'EOF'
APPLE_[A-Z_]*LICENSE_HEADER_START
APPLE_LLVM_LICENSE_HEADER
Apple Public Source License
Common Development and Distribution License
Redistribution and use in source and binary forms
Redistribution and use of this software in source and binary forms
Redistribution and use with or without modification
Redistribution of source code must retain the above copyright
Permission is hereby granted
Permission is granted to anyone to use
Permission to use copy modify
Permission to use reproduce prepare derivative works
Licensed under the Apache License
under the Apache License v2.0
Boost Software License
License terms of use http www unicode org copyright
placed in the public domain
into the public domain
released to the public domain
This (file|code|software|program) is in the public domain
jtc netbsd org Public domain
You may do whatever you want with this file
Permission to use or copy this software
conditions of distribution and use see copyright notice in
Everyone is granted permission to copy
EOF
# An SPDX line counts when the policy allows its licence.
ids=
while read -r verb id _; do
	[ "$verb" != allow ] || ids+=${ids:+|}${id//./\\.}
done <Tools/ci/licence-policy.txt
[ -n "$ids" ] || die "Tools/ci/licence-policy.txt allows no licence"
notices+=(-e "SPDX-License-Identifier:[^[:alnum:]]*($ids)([^[:alnum:].-]|\$)")

# Wording that contradicts an open licence. The word alone counts:
# `confidentiality` is not `confidential`.
wordings=()
while IFS= read -r line; do
	phrase_regex "$line"
	wordings+=(-e "(^|[^[:alnum:]_])$regex([^[:alnum:]_]|\$)")
done <<'EOF'
confidential
proprietary
unpublished works?
trade secrets? of
apple confidential
apple internal use license
do not (re)?distribute
(may|must) not be (re)?distributed
not for (re)?distribution
non disclosure agreement
trade secrets? and
subject to the terms of the signed
evaluation agreement
in accordance with the terms of the agreement
not be used for commercial purposes
for non commercial (use|purposes) only
license for such commercial use
(academic|research|evaluation) purposes only
research and internal business purposes only
EOF

# scan <array> <-l or -L> <grep argument>...: set <array> to the files.
# -z reads a file as one record, and as text whatever its bytes are.
scan() {
	local -n into=$1
	shift
	into=()
	local rc
	# shellcheck disable=SC2034 # `into` names the caller's array
	mapfile -d '' -t into < <(grep -rizZE --exclude-dir=.git "$@")
	wait "$!"
	rc=$?
	[ "$rc" -le 1 ] || die "cannot scan the vendored trees"
}

# --- the trees -------------------------------------------------------------

vendors_read VENDORS
paths=()
bare=()
declare -A pruned
shopt -s nullglob nocaseglob
for i in "${!vendor_paths[@]}"; do
	path=${vendor_paths[i]}
	[ "${vendor_fetches[i]}" != true ] || continue
	[ -d "$path" ] || die "vendored tree ${vendor_names[i]} is missing: $path"
	paths+=("$path")
	while IFS= read -r item; do
		[ -z "$item" ] || pruned["$path/$item"]=1
	done <<<"${vendor_prunes[i]}"
	licences=()
	for f in "$path"/*licen[cs]e* "$path"/copying*; do
		[ -f "$f" ] && [ ! -L "$f" ] && [ -s "$f" ] && licences+=("$f")
	done
	if [ "${#licences[@]}" -eq 0 ]; then
		bare+=("$path")
		[ "$list" -eq 0 ] || echo "no root licence file: $path"
	fi
done
shopt -u nullglob nocaseglob
[ "${#paths[@]}" -gt 0 ] || die "VENDORS names no tree in the repository"
while IFS= read -r f; do
	fail "$f: a symbolic link in a vendored tree, which no gate reads"
done < <(find "${paths[@]}" -type l)

# is_pruned <path>: whether the path or a directory above it is pruned, which
# forge vendors check judges.
is_pruned() {
	local p=$1
	while [[ $p == */* ]]; do
		[ -z "${pruned[$p]:-}" ] || return 0
		p=${p%/*}
	done
	return 1
}

# --- the reviewed entries --------------------------------------------------

# covered[dir/] and unlicensed[path or dir/] and worded[file] hold the line
# number of an entry, used[line] the files it accepted.
declare -A covered unlicensed worded used expected subject licence_of pinned files_of
if [ "$list" -eq 0 ]; then
	[ -r "$reviewed" ] || die "$reviewed is missing"
	n=0
	while IFS= read -r line || [ -n "$line" ]; do
		n=$((n + 1))
		case $line in
		'' | '#'*) continue ;;
		esac
		IFS=$'\t' read -r kind path value reason rest <<<"$line"
		if [ -z "${reason:-}" ] || [ -n "${rest:-}" ]; then
			die "$reviewed:$n: not four fields parted by tabs, with a reason last"
		fi
		[[ $reason == *[[:alpha:]]*' '*[[:alpha:]]* ]] ||
			die "$reviewed:$n: '$reason' is not a reason"
		validate_rel "${path%/}" "$reviewed:$n: path"
		inside=0
		for p in "${paths[@]}"; do
			[[ $path != "$p"/* ]] || inside=1
		done
		[ "$inside" -eq 1 ] || die "$reviewed:$n: $path is not inside a vendored tree"
		[ -e "$path" ] || die "$reviewed:$n: $path does not exist"
		[ -z "${subject[$kind$'\t'$path]:-}" ] || die "$reviewed:$n: a second entry for $path"
		subject[$kind$'\t'$path]=$n
		case $kind in
		licence)
			[[ $path == */ ]] || die "$reviewed:$n: a licence entry names a directory/"
			pin=${value#*:} value=${value%%:*}
			[[ $pin =~ ^[0-9a-f]{64}$ ]] || die "$reviewed:$n: no sha256 after the licence file"
			validate_rel "$value" "$reviewed:$n: licence file"
			if [ ! -s "$path$value" ] || [ -L "$path$value" ]; then
				die "$reviewed:$n: $path$value is not a licence file"
			fi
			covered[$path]=$n
			licence_of[$n]=$path$value
			pinned[$n]=$pin
			;;
		notice)
			pin=${value#*:} value=${value%%:*}
			[[ $pin =~ ^[0-9a-f]{64}$ ]] || die "$reviewed:$n: no sha256 after the number"
			[[ $value =~ ^[1-9][0-9]*$ ]] || die "$reviewed:$n: '$value' is not a number of files"
			[[ $path == */ ]] || [ "$value" -eq 1 ] || die "$reviewed:$n: one file is 1 file"
			unlicensed[$path]=$n
			expected[$n]=$value
			pinned[$n]=$pin
			;;
		wording)
			[[ $value =~ ^[0-9a-f]{64}$ ]] || die "$reviewed:$n: '$value' is not a sha256"
			[ -f "$path" ] || die "$reviewed:$n: $path is not a file"
			worded[$path]=$n
			expected[$n]=$value
			;;
		*) die "$reviewed:$n: unknown kind '$kind'" ;;
		esac
	done <"$reviewed"
fi

# kept[file] holds the line number of a file of the baseline, met[file] whether
# it was found without a notice.
declare -A kept met
sums=()
if [ "$list" -eq 0 ]; then
	[ -r "$baseline" ] || die "$baseline is missing"
	n=0
	while IFS= read -r line || [ -n "$line" ]; do
		n=$((n + 1))
		case $line in
		'' | '#'*) continue ;;
		esac
		sha=${line%%  *} line=${line#*  }
		[[ $sha =~ ^[0-9a-f]{64}$ ]] || die "$baseline:$n: not a sha256, two blanks and a path"
		validate_rel "$line" "$baseline:$n: path"
		[ -z "${kept[$line]:-}" ] || die "$baseline:$n: a second entry for $line"
		kept[$line]=$n
		sums+=("$sha  $line")
	done <"$baseline"
fi

# --- source files without a notice ------------------------------------------

without=0
missing=()
if [ "${#bare[@]}" -gt 0 ]; then
	scan missing -L "${include[@]}" "${notices[@]}" -- "${bare[@]}"
	# A script without an extension says what it is in its first two bytes.
	while IFS= read -r -d '' f; do
		first=
		IFS= read -r -N 2 first <"$f" 2>/dev/null || true
		[ "$first" = '#!' ] || continue
		grep -qizE "${notices[@]}" -- "$f" || missing+=("$f")
	done < <(find "${bare[@]}" -type f ! -name '*.*' -print0 2>/dev/null)
fi
for f in "${missing[@]}"; do
	is_pruned "$f" && continue
	[ -s "$f" ] || continue
	if [ "$list" -eq 1 ]; then
		echo "no notice: $f"
		continue
	fi
	without=$((without + 1))
	# The nearest entry decides: the file's own, then each directory above it.
	by=${unlicensed[$f]:-}
	p=$f
	while [ -z "$by" ] && [[ $p == */* ]]; do
		p=${p%/*}
		by=${unlicensed[$p/]:-${covered[$p/]:-}}
	done
	if [ -n "${kept[$f]:-}" ] && [ -z "$by" ]; then
		met[$f]=1
	elif [ -z "$by" ]; then
		fail "$f: no licence notice, and no licence file at the root of its tree"
	else
		used[$by]=$((${used[$by]:-0} + 1))
		[ -z "${expected[$by]:-}" ] || files_of[$by]+=$f$'\n'
	fi
done

# --- files whose wording contradicts a licence -------------------------------

marked=()
scan marked -l "${wordings[@]}" -- "${paths[@]}"
# In UTF-16 a zero byte parts the letters.
wide=
for word in confidential proprietary; do
	for ((i = 0; i < ${#word}; i++)); do
		char=${word:i:1}
		wide+="[$char${char^^}]\\x00"
	done
	wide+='|'
done
while IFS= read -r -d '' f; do
	marked+=("$f")
done < <(grep -rlaZP -e "(${wide%|})(?![A-Za-z]\\x00)" -- "${paths[@]}" 2>/dev/null)
# NeXT's sentence, and CMU's, points to an agreement nobody else has. Where Apple later put
# an APSL notice above it, that notice covers the file; without a notice the
# sentence is all the file says about its licence.
phrase_regex 'Software License Agreement specifies the terms and conditions for (use and )?redistribution'
next=()
scan next -l -e "$regex" -- "${paths[@]}"
if [ "${#next[@]}" -gt 0 ]; then
	alone=()
	scan alone -L "${notices[@]}" -- "${next[@]}"
	marked+=("${alone[@]}")
fi
worded_n=0
for f in "${marked[@]}"; do
	is_pruned "$f" && continue
	# The APSL itself speaks of "other proprietary notices and disclaimers of
	# Apple", so that sentence is cut out before the file is judged.
	text=$(tr -cs '[:alnum:]_' ' ' <"$f")
	rest=${text//proprietary notices and disclaimers of Apple/}
	if [ "$rest" != "$text" ]; then
		grep -qizE "${wordings[@]}" <<<"$rest" || continue
	fi
	if [ "$list" -eq 1 ]; then
		echo "wording: $f"
		continue
	fi
	worded_n=$((worded_n + 1))
	by=${worded[$f]:-}
	if [ -z "$by" ]; then
		fail "$f: says it is confidential, proprietary, unpublished or limited in its use"
		continue
	fi
	used[$by]=1
	sha=$(sha256sum -- "$f") || die "cannot hash $f"
	sha=${sha#\\}
	[ "${sha%% *}" = "${expected[$by]}" ] ||
		fail "$reviewed:$by: $f has changed since it was reviewed"
done
[ "$list" -eq 0 ] || exit 0

for key in "${!subject[@]}"; do
	n=${subject[$key]}
	if [ -z "${used[$n]:-}" ]; then
		fail "$reviewed:$n: ${key#*$'\t'}: the entry accepts nothing"
	elif [[ $key == licence* ]]; then
		sha=$(sha256sum <"${licence_of[$n]}") || die "cannot hash ${licence_of[$n]}"
		[ "${sha%% *}" = "${pinned[$n]}" ] ||
			fail "$reviewed:$n: ${licence_of[$n]} has changed since it was reviewed"
	elif [[ $key == notice* ]] && [ "${used[$n]}" -ne "${expected[$n]}" ]; then
		fail "$reviewed:$n: ${key#*$'\t'}: ${expected[$n]} files were reviewed, ${used[$n]} have no notice"
	elif [[ $key == notice* ]]; then
		sha=$(printf '%s' "${files_of[$n]}" | sort | tr '\n' '\0' | xargs -0 sha256sum -- | sha256sum) ||
			die "cannot hash the files of $reviewed:$n"
		[ "${sha%% *}" = "${pinned[$n]}" ] ||
			fail "$reviewed:$n: ${key#*$'\t'}: the files have changed since they were reviewed (now ${sha%% *})"
	fi
done

if [ "${#sums[@]}" -gt 0 ]; then
	while IFS= read -r line; do
		[[ $line != *': FAILED' ]] || fail "$baseline: ${line%: FAILED} is not the file that was accepted"
	done < <(printf '%s\n' "${sums[@]}" | sha256sum --check --quiet 2>/dev/null)
fi
for f in "${!kept[@]}"; do
	[ -n "${met[$f]:-}" ] ||
		fail "$baseline:${kept[$f]}: $f is gone, has a notice or has an entry of its own"
done

if [ "$status" -ne 0 ]; then
	echo "licence notice gate: FAILED" >&2
	exit 1
fi
echo "licence notice gate OK: ${#paths[@]} trees, ${#bare[@]} without a root licence file; $without files without a notice are accepted, ${#met[@]} of them by the baseline, and $worded_n with contradicting wording are reviewed"
