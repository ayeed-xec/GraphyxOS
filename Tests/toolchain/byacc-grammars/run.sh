#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
cd "$root"
base=${BUILD_DIR:-build}/byacc-grammars
mkdir -p "$base"
out=$(mktemp -d "$base/run.XXXXXX")

count=0
for name in OSUnserialize OSUnserializeXML; do
    byacc -p "$name" -o "$out/$name.tab.c" "Kernel/xnu/libkern/c++/$name.y"
    if ! grep -q '^#define YYBYACC 1' "$out/$name.tab.c"; then
        echo "byacc-grammars: $out/$name.tab.c was not written by byacc" >&2
        exit 1
    fi
    count=$((count + 1))
done
echo "byacc-grammars: $count parsers regenerated"
