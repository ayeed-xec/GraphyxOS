#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The xHCI core (Kernel/Extensions/AppleUSBXHCI/src/xhci.c) and the table of
# devices and the root hubs above it (devices.c, roothub.c) against a model of a controller, with both compilers and the sanitizers, and with endpoint rings
# of one segment (as the driver has them) and of three (so that links between
# segments and the one link that turns the cycle are walked).
#
#   FUZZ_SECONDS  how long the fuzzer runs; 5 otherwise
#   BUILD_DIR   where the programs go; a fresh temporary folder otherwise
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/xhci.XXXXXX")}
mkdir -p "$dir"
src=$root/Kernel/Extensions/AppleUSBXHCI/src

# build_fuzz <segments> <output>
build_fuzz() {
	clang -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
		-fsanitize=address,undefined,fuzzer -fno-sanitize-recover=all \
		-DXHCI_ENDPOINT_SEGMENTS="${1}u" -DXHCI_OBSERVED=model_observed -I"$src" \
		-o "$2" "$root/Tests/host/xhci/fuzz.c" "$src/xhci.c" "$src/devices.c" "$src/roothub.c"
}
if [ -n "${FUZZ_OUT:-}" ]; then
	for segments in 1 3; do
		build_fuzz "$segments" "$FUZZ_OUT/xhci$segments"
		echo "-max_len=2048 -timeout=25" >"$FUZZ_OUT/xhci$segments.flags"
	done
	exit 0
fi

pids=()
for compiler in clang gcc-14; do
	for segments in 1 3; do
		(
			"$compiler" -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion \
				"-fsanitize=address,undefined" -fno-sanitize-recover=all \
				-DXHCI_ENDPOINT_SEGMENTS="${segments}u" -DXHCI_OBSERVED=model_observed -I"$src" \
				-o "$dir/check-$compiler-$segments" "$root/Tests/host/xhci/check.c" "$src/xhci.c" "$src/devices.c" "$src/roothub.c"
			"$dir/check-$compiler-$segments" >"$dir/out-$compiler-$segments.txt"
		) &
		pids+=("$!")
	done
done
status=0
for pid in "${pids[@]}"; do
	wait "$pid" || status=1
done
for compiler in clang gcc-14; do
	for segments in 1 3; do
		while IFS= read -r line; do
			printf '%s, %s segments: %s\n' "$compiler" "$segments" "$line"
		done <"$dir/out-$compiler-$segments.txt"
	done
done
[ "$status" -eq 0 ] || exit 1

# The same model, with every lie of the controller chosen by a fuzzer.
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$dir/fuzz-probe" - >/dev/null 2>&1; then
	pids=()
	for segments in 1 3; do
		(
			build_fuzz "$segments" "$dir/fuzz-$segments"
			"$dir/fuzz-$segments" -max_total_time="${FUZZ_SECONDS:-5}" -max_len=2048 -timeout=25 \
				-artifact_prefix="$dir/" >"$dir/fuzz-$segments.log" 2>&1 || {
				tail -n 40 "$dir/fuzz-$segments.log" >&2
				exit 1
			}
			tail -n 1 "$dir/fuzz-$segments.log"
		) &
		pids+=("$!")
	done
	for pid in "${pids[@]}"; do
		wait "$pid" || status=1
	done
	[ "$status" -eq 0 ] || exit 1
else
	echo "xhci: PARTIAL SKIP fuzzer: this clang has none"
fi
echo "xhci: both compilers, rings of 1 and 3 segments, 0 failed"
