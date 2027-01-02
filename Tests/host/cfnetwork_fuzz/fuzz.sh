#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The fuzz targets of CFNetwork's parsers with libFuzzer, ASan and UBSan
# (ADR-539). The targets run beside each other.
#
#   BUILD_DIR      a fresh directory for programs, corpora, logs and findings
#   FUZZ_SECONDS   run time of each target (default 60)
#   FUZZ_TARGETS   which of them (default: message request url)
#   FUZZ_JOBS      processes for each target (default 1)
#   FUZZ_MAX_LEN   longest input (default 4096)
#   FUZZ_CORPUS    a directory with message/, request/ and url/ to start from;
#                  it is read only
#
# There is no fallback: without the fuzzer's runtime this fails.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/cfnetwork_fuzz.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
here="$root/Tests/host/cfnetwork_fuzz"
source="$root/Frameworks/CFNetwork/src"
secs=${FUZZ_SECONDS:-60}
cc=${FUZZ_CC:-clang}
read -r -a targets <<<"${FUZZ_TARGETS:-message request url}"

flags=(-std=gnu11 -g -Wall -Wextra -Werror -Wshadow -Wconversion
	"-fsanitize=address,undefined" -fno-sanitize-recover=all -I"$source")
reference="$root/Tests/host/cfnetwork_http1_diff"

build() {
	"$cc" "${flags[@]}" -O2 -fsanitize=fuzzer -o "$dir/$1" "$here/$1.c" "${@:2}"
}

pids=()
for target in "${targets[@]}"; do
	case $target in
	message) build message "$source/http1.c" "$reference/reference.c" & ;;
	request) build request "$source/http1.c" & ;;
	url) build url "$source/url.c" & ;;
	*)
		echo "cfnetwork_fuzz: no target $target" >&2
		exit 2
		;;
	esac
	pids+=($!)
done
for pid in "${pids[@]}"; do wait "$pid"; done

for target in "${targets[@]}"; do
	mkdir -p "$dir/corpus/$target" "$dir/findings/$target"
done
if [ -d "$dir/corpus/message" ]; then
	"$cc" "${flags[@]}" -O1 -o "$dir/seeds" "$source/http1.c" "$reference/reference.c" \
		"$reference/check.c"
	"$dir/seeds" --seeds "$dir/corpus/message" 200
fi
if [ -d "$dir/corpus/request" ]; then
	printf '\003\001\004HGET/HostExample' >"$dir/corpus/request/seed-get"
fi
if [ -d "$dir/corpus/url" ]; then
	printf 'https://u:p@h.example:8443/a/b?c=d#e' >"$dir/corpus/url/seed-full"
	printf 'http://[2001:db8::1]:80/' >"$dir/corpus/url/seed-literal"
fi

pids=()
names=()
for target in "${targets[@]}"; do
	old=()
	if [ -n "${FUZZ_CORPUS:-}" ] && [ -d "$FUZZ_CORPUS/$target" ]; then
		old=("$FUZZ_CORPUS/$target")
	fi
	for ((job = 0; job < ${FUZZ_JOBS:-1}; job++)); do
		"$dir/$target" -max_total_time="$secs" -max_len="${FUZZ_MAX_LEN:-4096}" -timeout=25 \
			-rss_limit_mb=3000 -dict="$here/http.dict" -print_final_stats=1 -reload=60 \
			-artifact_prefix="$dir/findings/$target/" \
			"$dir/corpus/$target" ${old[@]+"${old[@]}"} >"$dir/$target.$job.log" 2>&1 &
		pids+=($!)
		names+=("$target.$job")
	done
done

failed=0
for i in "${!pids[@]}"; do
	status=0
	wait "${pids[$i]}" || status=$?
	log="$dir/${names[$i]}.log"
	runs=$(grep -o 'stat::number_of_executed_units: *[0-9]*' "$log" | grep -o '[0-9]*$' || true)
	echo "cfnetwork_fuzz: ${names[$i]}: ${secs} s, ${runs:-0} inputs, exit $status"
	if [ "$status" -ne 0 ] || [ -z "$runs" ]; then
		tail -n 60 "$log"
		failed=1
	fi
done
if [ "$failed" -ne 0 ]; then
	echo "cfnetwork_fuzz: FINDING, see $dir/findings"
	exit 1
fi
echo "cfnetwork_fuzz: no finding"
