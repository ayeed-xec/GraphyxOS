#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The long run of fuzz.c with libFuzzer, ASan and UBSan that Docs/spec/Security.md asks
# for before the certificates are merged. FUZZ_SECONDS sets the time (default 30),
# FUZZ_JOBS the processes (default 1). Folders given as arguments are more seeds, such as
# the corpus of an earlier run, so that a long run can be made of parts. Findings and the
# corpus stay in BUILD_DIR. With FUZZ_OUT set it only builds, for
# Tools/ci/fuzz-run.sh (ADR-881).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/Security_fuzz.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/Security/library.sh
. "$root/Tests/host/Security/library.sh"

mkdir "$dir/seeds" "$dir/corpus"
clang -std=gnu11 -o "$dir/mkseeds" "$here/seeds.c"
"$dir/mkseeds" "$dir/seeds"
build "$dir/fuzz" -fsanitize=fuzzer,address,undefined "$here/fuzz.c"
if [ -n "${FUZZ_OUT:-}" ]; then
	# Tools/ci/fuzz-run.sh runs the program: it gets it, its seeds and its flags.
	cp "$dir/fuzz" "$FUZZ_OUT/security"
	cp -R "$dir/seeds" "$FUZZ_OUT/security.seeds"
	echo "-max_len=4096 -timeout=10 -reload=30" >"$FUZZ_OUT/security.flags"
	exit 0
fi

running=()
for ((i = 1; i <= ${FUZZ_JOBS:-1}; i++)); do
	"$dir/fuzz" -max_total_time="${FUZZ_SECONDS:-30}" -max_len=4096 -timeout=10 -reload=30 \
		-print_final_stats=1 -artifact_prefix="$dir/" "$dir/corpus" "$dir/seeds" "$@" \
		>"$dir/job-$i.log" 2>&1 &
	running+=($!)
done
status=0
for i in "${!running[@]}"; do
	wait "${running[$i]}" || {
		status=1
		echo "Security fuzz: job $((i + 1)) failed" >&2
	}
	tail -n 12 "$dir/job-$((i + 1)).log"
done
exit "$status"
