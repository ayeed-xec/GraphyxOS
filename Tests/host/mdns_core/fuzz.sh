#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# fuzz.sh packet|client [folder...]: the long run of fuzz_packet.c or fuzz_client.c with
# libFuzzer, ASan and UBSan that ADR-1192 asks for. FUZZ_SECONDS sets the time (default
# 30), FUZZ_JOBS the processes (default 1); FUZZ_MEMORY=1 takes MSan in place of the two.
# The folders are more seeds, such as the corpus of an earlier run, so that a long run can
# be made of parts. Findings and the corpus stay in BUILD_DIR.
set -euo pipefail

target=${1:?packet or client}
shift
case $target in
packet) check=core_check ;;
client) check=client_check ;;
*)
	echo "fuzz.sh: packet or client, not $target" >&2
	exit 2
	;;
esac
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
mkdir -p "$root/.scratch/mdns_core"
dir=${BUILD_DIR:-$(mktemp -d "$root/.scratch/mdns_core/fuzz.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/mdns_core/library.sh
. "$root/Tests/host/mdns_core/library.sh" >"$dir/patches.log"

[ "${FUZZ_MEMORY:-0}" != 1 ] || clang_sanitizers=("${memory[@]}")
mkdir "$dir/seeds" "$dir/corpus"
objects "$dir/objects" clang -O1 -fsanitize=fuzzer-no-link "${clang_sanitizers[@]}"
program "$dir/objects" "$check" clang "${clang_sanitizers[@]}"
"$dir/objects/$check" seeds "$dir/seeds"
program "$dir/objects" "fuzz_$target" clang -fsanitize=fuzzer "${clang_sanitizers[@]}"

# For Tools/ci/fuzz-run.sh: the program and its seeds, which that script runs.
if [ -n "${FUZZ_OUT:-}" ]; then
	cp "$dir/objects/fuzz_$target" "$FUZZ_OUT/$target"
	cp -R "$dir/seeds" "$FUZZ_OUT/$target.seeds"
	echo "-max_len=4096 -timeout=10" >"$FUZZ_OUT/$target.flags"
	exit 0
fi

jobs=()
for ((i = 1; i <= ${FUZZ_JOBS:-1}; i++)); do
	"$dir/objects/fuzz_$target" -max_total_time="${FUZZ_SECONDS:-30}" -max_len=4096 \
		-timeout=10 -reload=30 -print_final_stats=1 -artifact_prefix="$dir/" \
		"$dir/corpus" "$dir/seeds" "$@" >"$dir/job-$i.log" 2>&1 &
	jobs+=($!)
done
status=0
for i in "${!jobs[@]}"; do
	wait "${jobs[$i]}" || {
		status=1
		echo "mdns_core fuzz: job $((i + 1)) failed" >&2
	}
	tail -n 12 "$dir/job-$((i + 1)).log"
done
exit "$status"
