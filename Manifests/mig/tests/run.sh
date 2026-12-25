#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Every mig test against one mig: `forge test mig` runs this with the stage-1 mig
# that Tools/toolchain/buildtools.sh builds from Manifests/mig.
#
# usage: run.sh [path/to/mig]   (default: the stage-1 mig)
#
# Each run's files go to a new mig-tests.* under BUILD_DIR (default: build/
# in the tree), one directory per test, left for inspection (AGENTS.md:
# nothing here deletes files).
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
MIG=${1:-$("$ROOT/Tools/toolchain/buildtools.sh" --print-bin)/mig}

OUT=${BUILD_DIR:-$ROOT/build}
mkdir -p "$OUT"
RUN=$(mktemp -d "$OUT/mig-tests.XXXXXX")
for t in golden arch depfile directives; do
	bash "$HERE/$t.sh" --work "$RUN/$t" "$MIG"
done
echo "mig tests: all passed"
