#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The parsers of fseventsd under libFuzzer with AddressSanitizer and
# UndefinedBehaviorSanitizer (ADR-539).
#
#   fuzz.sh [request|records|batch]...      (all three without an argument)
#
# FUZZ_TIME (20) is the seconds of each, FUZZ_JOBS (1) its processes, and FUZZ_DIR a
# folder whose corpus a later run goes on with. A missing libFuzzer is a failure. With
# FUZZ_OUT set it only builds, for Tools/ci/fuzz-run.sh (ADR-881).
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
mkdir -p "$root/.scratch/fseventsd"
dir=$(mktemp -d "$root/.scratch/fseventsd/fuzz.XXXXXX")
keep=${FUZZ_DIR:-$dir}
src="$root/Services/fseventsd/src"
launchd="$root/Services/launchd/src"
[[ $# -gt 0 ]] || set -- request records batch

pids=()
for name in "$@"; do
	case $name in
	request) target=1 ;;
	records) target=2 ;;
	batch) target=3 ;;
	*)
		echo "fseventsd: no fuzz target $name" >&2
		exit 2
		;;
	esac
	"${CC:-clang}" -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow -O1 -g \
		-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined \
		-DFUZZ_TARGET="$target" -I"$src" -I"$launchd" -o "$dir/$name" "$here/fuzz.c" \
		"$src"/{device,ids,routes,changes,wire,streams}.c "$launchd"/{map,hash}.c
	mkdir -p "$keep/corpus-$name" "$dir/seed-$name"
	# One small valid message, so that the time goes into what comes after its head.
	case $name in
	request)
		printf '\1\0\0\0\20\0\0\0\377\377\377\377\377\377\377\377\0\0\0\0\0\0\0\0\1\0\0\0\0\0\0\0\2\0\0\0\5\0\0\0/\0/w\0' >"$dir/seed-$name/one"
		;;
	records)
		printf '\1\0\0\0\7\0\0\0\2\0\5\0/w/f\0\0\0' >"$dir/seed-$name/one"
		;;
	batch)
		printf '\1\0\0\0\1\0\0\0\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1\1\0\3\0\0\0/w\0\0\0\0\0\0' >"$dir/seed-$name/one"
		;;
	esac
	if [[ -n ${FUZZ_OUT:-} ]]; then
		cp "$dir/$name" "$FUZZ_OUT/$name"
		cp -R "$dir/seed-$name" "$FUZZ_OUT/$name.seeds"
		echo "-max_len=4096 -timeout=20 -rss_limit_mb=1024" >"$FUZZ_OUT/$name.flags"
		continue
	fi
	for job in $(seq "${FUZZ_JOBS:-1}"); do
		"$dir/$name" -max_total_time="${FUZZ_TIME:-20}" -max_len=4096 -rss_limit_mb=1024 \
			-timeout=20 -print_final_stats=1 -artifact_prefix="$dir/$name-$job-" \
			"$keep/corpus-$name" "$dir/seed-$name" >"$dir/$name-$job.log" 2>&1 &
		pids+=("$! $name-$job")
	done
done
status=0
for entry in "${pids[@]}"; do
	if wait "${entry%% *}"; then
		log="$dir/${entry##* }.log"
		cases=$(grep -a 'number_of_executed_units' "$log")
		echo "fseventsd: fuzz ${entry##* }: ${cases##* } inputs, no finding"
	else
		tail -n 40 "$dir/${entry##* }.log" >&2
		status=1
	fi
done
exit "$status"
