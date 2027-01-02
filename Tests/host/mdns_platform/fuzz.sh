#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# fuzz.sh routes|hosts [folder...]: fuzz_routes.c, what the routing socket says, or
# fuzz_hosts.c, the text of /etc/hosts, with libFuzzer, ASan and UBSan (ADR-1192).
# FUZZ_SECONDS sets the time (default 30); the folders are more seeds, such as the corpus
# of an earlier run. Findings and the corpus stay in BUILD_DIR.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
case ${1:-} in routes | hosts) ;; *)
	echo "usage: fuzz.sh routes|hosts [folder...]" >&2
	exit 2
	;;
esac
target=fuzz_$1
shift
mkdir -p "$root/.scratch/mdns_platform"
dir=${BUILD_DIR:-$(mktemp -d "$root/.scratch/mdns_platform/fuzz.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/mdns_platform/library.sh
. "$root/Tests/host/mdns_platform/library.sh" >"$dir/patches.log"

mkdir "$dir/corpus"
mine+=("$here/$target.c")
objects "$dir/objects" clang -O1 -fsanitize=fuzzer-no-link "${clang_sanitizers[@]}"
platform_program "$dir/objects" "$target" clang -fsanitize=fuzzer "${clang_sanitizers[@]}"
"$dir/objects/$target" -max_total_time="${FUZZ_SECONDS:-30}" -max_len=2048 -timeout=10 \
	-print_final_stats=1 -artifact_prefix="$dir/" "$dir/corpus" "$@"
