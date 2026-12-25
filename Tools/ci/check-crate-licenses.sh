#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Every crate a Cargo.lock resolves must be under a licence ADR-24 accepts
# (GAP-09). `cargo tree --locked` is the resolution the build itself uses, so a
# lockfile that grew a copyleft dependency fails here before the image ships it.
#
# CRATE_LICENSES_FILE replays a saved `cargo tree --format '{p}|{l}'` listing;
# the planted test uses it to prove the check can fail on an offline runner.
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

# The rule and the lists come from licence-policy.sh and licence-policy.txt,
# which `forge audit` reads as well: a crate is judged exactly as a source header
# is, and a copyleft term fails it however it is combined, OR included.
# shellcheck source=Tools/ci/licence-policy.sh
. "$root/Tools/ci/licence-policy.sh"

status=0
checked=0

# cargo writes its registry cache before it resolves anything. A run as a user
# who does not own the shared CARGO_HOME (the gate image, run as anyone but
# root) fails there, the listing comes back empty, and the gate answers "no
# third-party crate was seen" — a wrong verdict about licences rather than no
# answer at all. Point cargo at a directory this user owns instead; the EXIT
# trap below removes it.
cargo_home=${CARGO_HOME:-${HOME:-/root}/.cargo}
made_cargo_home=""
if [ -z "${CRATE_LICENSES_FILE:-}" ] &&
	[ ! -w "$cargo_home" ] && [ ! -w "$(dirname -- "$cargo_home")" ]; then
	made_cargo_home=$(mktemp -d) || exit 1
	export CARGO_HOME=$made_cargo_home
fi

if [ -n "${CRATE_LICENSES_FILE:-}" ]; then
	listing=$(cat -- "$CRATE_LICENSES_FILE") || {
		echo "error: cannot read CRATE_LICENSES_FILE $CRATE_LICENSES_FILE" >&2
		exit 1
	}
else
	# A literal pathspec matches only the repository root, so the lockfiles are
	# found with glob magic.
	locks=$(git ls-files -- ':(glob)**/Cargo.lock' ':!Kernel/xnu/**' ':!Tools/mig/**')
	if [ -z "$locks" ]; then
		echo "error: no Cargo.lock is tracked; the gate can see no licences" >&2
		exit 1
	fi
	listing=""
	trap '[ -z "$made_cargo_home" ] || rm -rf "$made_cargo_home"' EXIT
	# A new directory per run that is kept, not a temporary file removed on
	# exit (AGENTS.md).
	run_dir=${BUILD_DIR:-$root/build}/crates
	mkdir -p "$run_dir" && run_dir=$(mktemp -d "$run_dir/run.XXXXXX") || exit 1
	n=0
	while IFS= read -r lock; do
		manifest=${lock%Cargo.lock}Cargo.toml
		n=$((n + 1))
		errlog=$run_dir/cargo-tree.$n.err
		# cargo prints its progress on stderr: keep it there instead of mixing
		# it into the listing, where a line without a `|` would read as a crate.
		if ! out=$(cargo tree --locked --prefix none --edges normal,build \
			--manifest-path "$manifest" --format '{p}|{l}' 2>"$errlog"); then
			cat -- "$errlog" >&2
			echo "error: cargo tree failed for $manifest; the gate cannot see licences" >&2
			status=1
			continue
		fi
		listing+="${out}"$'\n'
	done <<<"$locks"
fi

while IFS= read -r line; do
	case $line in
	*'|'*) ;;
	*) continue ;; # progress lines and blanks are not crates
	esac
	# cargo tree marks a crate it already listed with " (*)", which can land
	# before the `|` as well as at the end of the line.
	line=${line// (\*)/}
	pkg=${line%%|*}
	lic=${line##*|}
	if [ -z "$lic" ]; then
		# A path crate is the workspace's own code and claims no third-party
		# licence. A registry crate with no licence field is exactly what
		# ADR-24 must stop, so it fails here instead of being skipped.
		case "$pkg" in
		*' ('*/*) continue ;;
		esac
		echo "error: $pkg has no licence field; the gate cannot judge it" >&2
		status=1
		continue
	fi
	case "$pkg" in
	*'('*')') pkg=${pkg% (*} ;;
	esac
	checked=$((checked + 1))
	licence_verdict "$pkg is licensed" "$lic" || status=1
done <<<"$listing"

if [ "$checked" -eq 0 ]; then
	echo "error: no third-party crate was seen; the gate checked nothing" >&2
	exit 1
fi
if [ "$status" -ne 0 ]; then
	echo "crate licence gate: FAILED" >&2
	exit 1
fi
echo "crate licence gate OK: $checked crates, all under an ADR-24 licence"
