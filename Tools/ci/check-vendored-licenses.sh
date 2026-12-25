#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Fingerprint the licence-bearing files of every vendored tree pinned by
# VENDORS (GAP-65). The audit walks the code we own; before this gate nothing
# looked inside Kernel/xnu or Tools/mig for copyleft material, so a
# GPL/LGPL/AGPL file could arrive there and no gate would say so.
#
# The fingerprint covers the licence texts at the tree root and one level below
# (LICENCE/LICENSE*/COPYING* under any case) and every file in the tree that
# carries an SPDX-License-Identifier header. Tools/ci/vendored-licenses.txt is
# the committed expectation: one tab-separated line per file and licence, in
# the order kind, tree, licence id, sha256, repository path. The gate fails on
# a new licence file or header, a changed sha256, a vanished licence, a path or
# id that escapes the tree, and any id ADR-22/ADR-24 does not accept.
#
# The `fetch = true` trees are not in the repository, so they cannot be
# fingerprinted without the network; `forge vendors check` pins their commits.
# Where one has been fetched into the checkout (the gates fetch byacc and
# unifdef; llvm/fetch.sh runs the same scan on llvm-project), every file in
# it is scanned instead and any GNU-family or other prohibited licence text or
# SPDX id fails the gate (licence_scan_tree, ADR-17). The committed trees get
# the same whole-tree text scan as well as their fingerprint.
# `--write` regenerates the expectation from the working tree and refuses to
# record an id outside the list, so a planted GPL header cannot be blessed.
#
# usage: check-vendored-licenses.sh [--write]
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
root_real=$(CDPATH="" cd -- "$root" && pwd -P)
cd "$root" || exit 1

expect=Tools/ci/vendored-licenses.txt
mode=check
if [ "$#" -gt 0 ]; then
	if [ "$#" -ne 1 ] || [ "$1" != --write ]; then
		echo "usage: $0 [--write]" >&2
		exit 2
	fi
	mode='write'
fi

if ! command -v sha256sum >/dev/null 2>&1; then
	echo "error: sha256sum is required for the vendored licence gate." >&2
	exit 1
fi

# This gate keeps its sets in associative arrays. bash 3.2, which macOS still
# ships as /bin/bash, has none, and without this check the gate used to exit 0
# having audited nothing. CI runs it in the pinned image, which has bash 5.
if [ "${BASH_VERSINFO[0]:-0}" -lt 4 ]; then
	echo "error: bash 4 or newer is required for the vendored licence gate" >&2
	echo "       (this shell is $BASH_VERSION); run it in the Tools/ci image." >&2
	exit 1
fi

status=0
notice() { echo "notice: $*"; }
die() {
	echo "error: $*" >&2
	exit 1
}

# The rule and the lists come from licence-policy.sh and licence-policy.txt,
# which `forge audit` and check-crate-licenses.sh read as well, so a vendored tree
# is judged exactly as a crate or a source header is.
# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"
# shellcheck source=Tools/ci/vendors.sh
. "$root/Tools/ci/vendors.sh"

declare -A reported_lic
check_licence() {
	local ctx=$1 expr=$2 key=$1$'\t'$2
	[ -n "${reported_lic[$key]:-}" ] && return 0
	reported_lic[$key]=1
	licence_verdict "$ctx: licence" "$expr" || status=1
}

# Relative paths from VENDORS, checked and resolved to a canonical directory
# under the repository root. A symlink that leaves the tree fails here.
canon_dir() {
	local p=$1 what=$2 dir
	validate_rel "$p" "$what"
	dir=$(CDPATH="" cd -- "$p" 2>/dev/null && pwd -P) ||
		die "$what '$p' is not a directory"
	case $dir in
	"$root_real"/*) ;;
	*) die "$what '$p' resolves outside the repository" ;;
	esac
	printf '%s\n' "$dir"
}

# --- VENDORS -------------------------------------------------------------

vendors_read VENDORS
tree_names=("${vendor_names[@]}")
tree_paths=("${vendor_paths[@]}")
tree_lics=("${vendor_lics[@]}")
tree_fetches=("${vendor_fetches[@]}")
tree_prunes=("${vendor_prunes[@]}")
declare -A tree_path_of
for i in "${!tree_names[@]}"; do
	tree_path_of[${tree_names[i]}]=${tree_paths[i]}
done

# `VENDORS.prune`, when the repository has one, names whole trees to leave
# alone. The per-entry `prune` lists above remove single generated files.
declare -A skip_tree
if [ -f VENDORS.prune ]; then
	while IFS= read -r line || [ -n "$line" ]; do
		case "$line" in
		"" | "#"*) continue ;;
		esac
		skip_tree[$line]=1
	done <VENDORS.prune
fi

# --- fingerprint every committed tree ------------------------------------

declare -A seen_cand seen_path disc_path disc_id
disc_lines=()
trees_seen=0
fetched_seen=0
files_seen=0

add_cand() {
	local f=$1 parent
	[ -f "$f" ] || return 0
	[ -L "$f" ] && die "$name: licence file is a symlink: $f"
	[[ $f == *[[:cntrl:]]* ]] && die "$name: licence path has a control character"
	parent=${f%/*}
	parent=$(CDPATH="" cd -- "$parent" 2>/dev/null && pwd -P) ||
		die "$name: cannot resolve $f"
	case $parent in
	"$root_real"/*) ;;
	*) die "$name: $f resolves outside the repository" ;;
	esac
	[ -n "${seen_cand[$f]:-}" ] && return 0
	seen_cand[$f]=1
	cands+=("$f")
}

# add_line <kind> <path> <sha> <id>
add_line() {
	local kind=$1 path=$2 sha=$3 id=$4 repo_rel
	repo_rel=$path
	check_licence "$name: $repo_rel" "$id"
	disc_lines+=("$kind"$'\t'"$name"$'\t'"$id"$'\t'"$sha"$'\t'"$repo_rel")
	seen_path["$name"$'\t'"$repo_rel"]=1
	disc_path["$name"$'\t'"$repo_rel"]=1
	disc_id["$name"$'\t'"$repo_rel"$'\t'"$id"]=1
}

shopt -s nullglob nocaseglob dotglob

declare -A pruned

for i in "${!tree_names[@]}"; do
	name=${tree_names[i]}
	path=${tree_paths[i]}
	lic=${tree_lics[i]}
	fetch=${tree_fetches[i]}
	prunes=${tree_prunes[i]}

	# Every entry's licence is judged, a fetched tree's too, as forge vendors
	# check judges it (ADR-33: one reading).
	check_licence "$name: VENDORS" "$lic"
	if [ -n "${skip_tree[$name]:-}${skip_tree[$path]:-}" ]; then
		notice "skipping $name: named by VENDORS.prune"
		continue
	fi
	if [ "$fetch" = true ]; then
		if [ ! -e "$path" ]; then
			notice "skipping $name: fetch tree, not fetched in this checkout"
			continue
		fi
		canon_dir "$path" "fetched tree $name" >/dev/null
		licence_scan_tree "$path" || status=1
		fetched_seen=$((fetched_seen + 1))
		continue
	fi
	[ -d "$path" ] || die "vendored tree $name is missing: $path"
	canon_dir "$path" "vendored tree $name" >/dev/null
	trees_seen=$((trees_seen + 1))

	# vendors.sh has split the list and checked each path, one per line.
	pruned=()
	while IFS= read -r item; do
		[ -z "$item" ] || pruned["$item"]=1
	done <<<"$prunes"
	# The fingerprint below covers licence files and SPDX headers only; a
	# GPL grant in a README or a source comment needs the text scan too.
	licence_scan_tree "$path" "${!pruned[@]}" || status=1
	cands=()
	for f in "$path"/*licen[cs]e* "$path"/*copying* \
		"$path"/*/*licen[cs]e* "$path"/*/*copying*; do
		add_cand "$f"
	done

	files=()
	[ "${#cands[@]}" -eq 0 ] ||
		mapfile -t files < <(printf '%s\n' "${cands[@]}" | LC_ALL=C sort)
	for f in "${files[@]}"; do
		rel=${f#"$path"/}
		[ -z "${pruned[$rel]:-}" ] || continue
		sha=$(sha256sum -- "$f") || die "$name: cannot hash $f"
		sha=${sha%% *}
		sha=${sha#\\}
		add_line licence-file "$f" "$sha" "$lic"
	done

	hdr_list=$(grep -rIil --exclude-dir=.git -- 'SPDX-License-Identifier:' "$path")
	grep_status=$?
	[ "$grep_status" -le 1 ] || die "$name: cannot scan $path for SPDX headers"
	hdrs=()
	if [ -n "$hdr_list" ]; then
		mapfile -t hdrs < <(printf '%s\n' "$hdr_list" | LC_ALL=C sort)
	fi
	for f in "${hdrs[@]}"; do
		rel=${f#"$path"/}
		if [ -n "${pruned[$rel]:-}" ]; then continue; fi
		[[ $f == *[[:cntrl:]]* ]] && die "$name: header path has a control character"
		parent=${f%/*}
		parent=$(CDPATH="" cd -- "$parent" 2>/dev/null && pwd -P) ||
			die "$name: cannot resolve $f"
		case $parent in
		"$root_real"/*) ;;
		*) die "$name: $f resolves outside the repository" ;;
		esac
		# The whole rest of the line is the expression, read as spdx_in_line in
		# license.rs reads it: the tag in any case, then the comment markers
		# stripped. A narrower reader judged `MIT, GPL-2.0-only` as `MIT`.
		hits=$(grep -io -- 'SPDX-License-Identifier:.*' "$f") ||
			die "$name: cannot read an SPDX header from $f"
		declare -A got=()
		while IFS= read -r hit; do
			spdx_value "$hit" || die "$name: empty SPDX id in $f"
			got[$spdx_expr]=1
		done <<<"$hits"
		sha=$(sha256sum -- "$f") || die "$name: cannot hash $f"
		sha=${sha%% *}
		sha=${sha#\\}
		ids=()
		mapfile -t ids < <(printf '%s\n' "${!got[@]}" | LC_ALL=C sort)
		for id in "${ids[@]}"; do
			add_line header "$f" "$sha" "$id"
		done
		unset got
	done
done

# A third-party tree under Libraries, Frameworks or Services must be pinned in
# VENDORS. Ours are the trees whose files name the GRAPHYX Authors; any other
# tree is third-party whether or not its licence is accepted, and GNU-family
# text inside any unpinned tree fails the gate as well.
for area in Libraries Frameworks Services; do
	[ -d "$area" ] || continue
	for path in "$area"/*; do
		[ -d "$path" ] || continue
		case ${path##*/} in .*) continue ;; esac
		pinned=0
		for p in "${tree_paths[@]}"; do
			if [ "$p" = "$path" ]; then
				pinned=1
				break
			fi
		done
		[ "$pinned" -eq 0 ] || continue
		[ -z "${skip_tree[$path]:-}" ] || continue
		licence_scan_tree "$path" || status=1
		foreign=
		while IFS= read -r -d '' f; do
			foreign=$f
			break
		done < <(grep -rILZ --exclude-dir=.git -- 'The GRAPHYX Authors' "$path")
		if [ -n "$foreign" ]; then
			echo "error: $foreign: third-party tree $path is not pinned in VENDORS" >&2
			status=1
		fi
	done
done

shopt -u nullglob nocaseglob dotglob

[ "$trees_seen" -gt 0 ] || die "no committed vendored tree was found to fingerprint"
[ "${#disc_lines[@]}" -gt 0 ] || die "no licence-bearing file was found in any vendored tree"
files_seen=${#seen_path[@]}

# --- write or compare the expectation ------------------------------------

if [ "$mode" = write ]; then
	[ "$status" -eq 0 ] || die "refusing to write $expect: a licence id is not accepted"
	tmp=$(mktemp) || die "cannot create a temporary file"
	trap 'rm -f "$tmp"' EXIT
	{
		printf '%s\n' '# SPDX-License-Identifier: BSD-2-Clause'
		printf '%s\n' '# Copyright (c) 2026 The GRAPHYX Authors'
		printf '%s\n' '#'
		printf '%s\n' '# Licence fingerprints of the vendored trees pinned by VENDORS (GAP-65).'
		printf '%s\n' '# One tab-separated line per file and licence: kind, tree, licence id,'
		printf '%s\n' '# sha256, path. Regenerate with: Tools/ci/check-vendored-licenses.sh --write'
		printf '%s\n' "# A licence-file row's id is the tree's VENDORS licence, not that file's text."
		printf '%s\n' "${disc_lines[@]}" | LC_ALL=C sort
	} >"$tmp" || die "cannot write $tmp"
	mv -- "$tmp" "$expect" || die "cannot replace $expect"
	trap - EXIT
	echo "vendored licence gate: wrote $expect: $trees_seen trees, $files_seen files"
	exit 0
fi

[ -f "$expect" ] || die "$expect is missing; run $0 --write"

declare -A exp_key exp_by_path disc_key
exp_lines=()
exp_line=0
exp_entries=0
while IFS=$'\t' read -r kind name id sha path rest; do
	exp_line=$((exp_line + 1))
	case "$kind" in
	"" | "#"*) continue ;;
	esac
	exp_entries=$((exp_entries + 1))
	[ -z "${rest:-}" ] ||
		die "$expect:$exp_line: more than five fields"
	case $kind in
	licence-file | header) ;;
	*) die "$expect:$exp_line: unknown kind '$kind'" ;;
	esac
	[ -n "${tree_path_of[$name]:-}" ] ||
		die "$expect:$exp_line: unknown tree '$name'"
	[ -n "$id" ] || die "$expect:$exp_line: empty licence id"
	[[ $id == *[[:cntrl:]]* ]] && die "$expect:$exp_line: control character in id"
	[[ $sha =~ ^[0-9a-f]{64}$ ]] ||
		die "$expect:$exp_line: '$sha' is not a sha256"
	validate_rel "$path" "$expect:$exp_line: path"
	case $path in
	"${tree_path_of[$name]}"/*) ;;
	*) die "$expect:$exp_line: '$path' is not inside ${tree_path_of[$name]}" ;;
	esac
	key=$kind$'\t'$name$'\t'$id$'\t'$sha$'\t'$path
	exp_key[$key]=1
	exp_lines+=("$key")
	exp_by_path["$name"$'\t'"$path"]+="$id"$'\t'"$sha"$'\n'
	check_licence "$name: $path" "$id"
done <"$expect"

[ "$exp_entries" -gt 0 ] || die "$expect has no entries"

for line in "${disc_lines[@]}"; do
	disc_key[$line]=1
done

report_changed() {
	local kind=$1 name=$2 path=$3 id=$4 sha=$5 old=$6
	local old_id old_sha
	old_id=${old%%$'\t'*}
	old=${old#*$'\t'}
	old_sha=${old%%$'\n'*}
	if [ "$old_id" = "$id" ]; then
		echo "error: $name: $path: sha256 changed from $old_sha to $sha" >&2
	elif [ "$kind" = licence-file ]; then
		echo "error: $name: $path: licence id changed from '$old_id' to '$id'" >&2
	else
		echo "error: $name: $path: licence header id changed from '$old_id' to '$id'" >&2
	fi
	status=1
}

for line in "${disc_lines[@]}"; do
	[ -n "${exp_key[$line]:-}" ] && continue
	IFS=$'\t' read -r kind name id sha path <<<"$line"
	old=${exp_by_path["$name"$'\t'"$path"]:-}
	if [ -n "$old" ]; then
		report_changed "$kind" "$name" "$path" "$id" "$sha" "$old"
	elif [ "$kind" = licence-file ]; then
		echo "error: $name: $path: new licence file has no expectation entry" >&2
		status=1
	else
		echo "error: $name: $path: new SPDX licence header has no expectation entry" >&2
		status=1
	fi
done

for line in "${exp_lines[@]}"; do
	[ -n "${disc_key[$line]:-}" ] && continue
	IFS=$'\t' read -r kind name id sha path <<<"$line"
	# A file still present with the same id but another hash is a change, and
	# the loop above already names the discovered side; only a file that is
	# gone, or an id that has vanished from it, is reported here.
	if [ -n "${disc_path["$name"$'\t'"$path"]:-}" ]; then
		[ -n "${disc_id["$name"$'\t'"$path"$'\t'"$id"]:-}" ] && continue
		echo "error: $name: $path: expected licence id '$id' is no longer present" >&2
		status=1
		continue
	fi
	if [ "$kind" = licence-file ]; then
		echo "error: $name: $path: expected licence file is missing" >&2
	else
		echo "error: $name: $path: expected SPDX licence header is gone" >&2
	fi
	status=1
done

if [ "$status" -ne 0 ]; then
	echo "vendored licence gate: FAILED" >&2
	exit 1
fi
echo "vendored licence gate OK: $trees_seen trees, $files_seen files, all under an ADR-24 licence; $fetched_seen fetched trees scanned whole, none with prohibited licence text"
