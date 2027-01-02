#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# fuzz.sh [folder...]: fuzz_routes.c with libFuzzer, ASan and UBSan (ADR-1192).
# FUZZ_SECONDS sets the time (default 30); the folders are more seeds, such as the corpus
# of an earlier run. Findings and the corpus stay in BUILD_DIR.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
mkdir -p "$root/.scratch/mdns_platform"
dir=${BUILD_DIR:-$(mktemp -d "$root/.scratch/mdns_platform/fuzz.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/mdns_platform/library.sh
. "$root/Tests/host/mdns_platform/library.sh" >"$dir/patches.log"

mkdir "$dir/corpus"
mine+=("$here/fuzz_routes.c")
objects "$dir/objects" clang -O1 -fsanitize=fuzzer-no-link "${clang_sanitizers[@]}"
platform_program "$dir/objects" fuzz_routes clang -fsanitize=fuzzer "${clang_sanitizers[@]}"
# For Tools/ci/fuzz-run.sh: the program, which that script runs.
if [ -n "${FUZZ_OUT:-}" ]; then
	cp "$dir/objects/fuzz_routes" "$FUZZ_OUT/routes"
	echo "-max_len=2048 -timeout=10" >"$FUZZ_OUT/routes.flags"
	exit 0
fi
"$dir/objects/fuzz_routes" -max_total_time="${FUZZ_SECONDS:-30}" -max_len=2048 -timeout=10 \
	-print_final_stats=1 -artifact_prefix="$dir/" "$dir/corpus" "$@"
