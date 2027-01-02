#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Fuzzes the font parser with libFuzzer, one process for each entry of fuzz.c.
#
#   FUZZ_SECONDS   for each entry, 60 when not set
#   FUZZ_JOBS      how many entries run at a time, the number of processors when not set
#   FUZZ_ENTRIES   the entries, all when not set
#   FUZZ_DIR       where the program, the corpus, the logs and the crashers go; a new
#                  directory when not set. A corpus that is there already is used.
#
# With FUZZ_OUT set it only builds into that folder, for Tools/ci/fuzz-run.sh: for each of
# FUZZ_ENTRIES the program <entry>, its seeds and its flags.
#
# Fails when an entry has a finding, and when the compiler has no libFuzzer.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
parser="$root/PrivateFrameworks/FontServices"
dir="${FUZZ_DIR:-$(mktemp -d)}"
seconds="${FUZZ_SECONDS:-60}"
jobs="${FUZZ_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
entries="${FUZZ_ENTRIES:-file cmap name post hmtx vmtx vorg glyph fvar avar gvar hvar mvar vvar cff cff2 charstring charstring2}"
mkdir -p "$dir"

flags=(-std=gnu11 -g -O1 -ffp-contract=off -fno-sanitize-recover=all
       -I "$parser/include" -I "$root/Tests/probes/coretext")
clang "${flags[@]}" -fsanitize=address,undefined -DFUZZ_STANDALONE -o "$dir/seeds" \
	"$here/fuzz.c" "$parser"/src/*.c -lm

limits=(-max_len=65536 -timeout=10 -rss_limit_mb=2048)
if [ -n "${FUZZ_OUT:-}" ]; then
	for entry in $entries; do
		mkdir "$FUZZ_OUT/$entry.seeds"
		"$dir/seeds" seeds "$FUZZ_OUT/$entry.seeds" "$entry"
		clang "${flags[@]}" -fsanitize=fuzzer,address,undefined -DENTRY="$entry" \
			-o "$FUZZ_OUT/$entry" "$here/entry.c" "$here/fuzz.c" "$parser"/src/*.c -lm
		echo "${limits[*]}" >"$FUZZ_OUT/$entry.flags"
	done
	exit 0
fi
clang "${flags[@]}" -fsanitize=fuzzer,address,undefined -o "$dir/fuzz" "$here/fuzz.c" \
	"$parser"/src/*.c -lm

fuzz_entry() {
	mkdir -p "$dir/corpus/$1" "$dir/found/$1"
	"$dir/seeds" seeds "$dir/corpus/$1" "$1"
	if FONTPARSER_ENTRY="$1" "$dir/fuzz" -max_total_time="$seconds" $limit_flags \
		-print_final_stats=1 \
		-artifact_prefix="$dir/found/$1/" "$dir/corpus/$1" >"$dir/$1.log" 2>&1; then
		echo "$1: no finding, $(grep number_of_executed_units "$dir/$1.log" | tr -dc 0-9) inputs"
	else
		echo "$1: FINDING, see $dir/$1.log and $dir/found/$1"
		tail -n 40 "$dir/$1.log"
		return 1
	fi
}
export -f fuzz_entry
limit_flags="${limits[*]}"
export dir seconds limit_flags

printf '%s\n' $entries | xargs -P "$jobs" -I{} bash -euc 'fuzz_entry {}'
