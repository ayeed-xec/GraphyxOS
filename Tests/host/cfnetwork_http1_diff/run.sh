#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/cfnetwork_http1_diff.XXXXXX")}
mkdir -p "$dir"
# shellcheck source=Tests/host/cfnetwork_http1/compiler.sh
. "$root/Tests/host/cfnetwork_http1/compiler.sh"

here="$root/Tests/host/cfnetwork_http1_diff"
"${build[@]}" -o "$dir/selftest" "$here/reference.c" "$here/selftest.c" &
selftest=$!
"${build[@]}" -o "$dir/check" "$root/Frameworks/CFNetwork/src/http1.c" "$here/reference.c" \
	"$here/check.c"
wait "$selftest"
"$dir/selftest"

# ROUNDS random messages in all, in four processes that start from different seeds.
rounds=$((${ROUNDS:-200000} / 4))
seed=${SEED:-1}
pids=()
for i in 0 1 2 3; do
	"$dir/check" "$rounds" $((seed + i)) >"$dir/check.$i.log" 2>&1 &
	pids+=($!)
done
failed=0
for i in 0 1 2 3; do
	wait "${pids[$i]}" || failed=$((failed + 1))
	tail -n 30 "$dir/check.$i.log"
done
echo "cfnetwork_http1_diff: $((rounds * 4)) messages, $failed of 4 runs failed"
[ "$failed" -eq 0 ]
