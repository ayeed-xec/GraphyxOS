#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The speed of libaudiocore's loops, each vector form beside the scalar one. It
# judges nothing: one run on a shared machine is not a measurement.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/audiocore_bench.XXXXXX")}
mkdir -p "$dir"

library=$root/Libraries/libaudiocore
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -ffp-contract=off \
	-I"$library/include" -I"$library/src" -o "$dir/bench" \
	"$root/Tests/host/audiocore_bench/bench.c" "$library"/src/*.c -lm
"$dir/bench"
