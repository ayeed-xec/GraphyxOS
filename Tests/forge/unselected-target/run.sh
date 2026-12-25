#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The same-layer-acyclic pair plus `other`, whose only target is not in the
# S01 target table. Building or graphing libuser must not read other's
# targets; naming other (to build it or open its shell), or building or
# graphing the whole tree, which selects every component, must refuse its
# unknown target.
#
# forge test sets FORGE to the forge that runs this script.
#
# Each run copies its tree to a new directory under forge-tests/ in BUILD_DIR
# (default: the generated build/) and deletes nothing (AGENTS.md), so runs
# accumulate there.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/forge-tests"
mkdir -p "$tests"
tree=$(mktemp -d "$tests/unselected-target.XXXXXX")
cp -R "$root/Tests/forge/same-layer-acyclic/." "$root/Tests/forge/unselected-target/other" "$tree"

"$FORGE" --root "$tree" build -t x86_64-graphyx libuser
"$FORGE" --root "$tree" graph libuser

for args in "build -t x86_64-graphyx other" "build -t x86_64-graphyx" graph \
    "shell -t x86_64-graphyx --print other"; do
    code=0
    # shellcheck disable=SC2086 # each entry is a list of arguments
    out=$("$FORGE" --root "$tree" $args 2>&1) || code=$?
    if [ "$code" -eq 0 ] || ! grep -q "E-SCHEMA: other: unknown target 'vax-graphyx'" <<<"$out"; then
        printf '%s\n' "$out" >&2
        echo "unselected-target: forge $args exited $code without E-SCHEMA for vax-graphyx" >&2
        exit 1
    fi
done
echo "unselected-target: libuser built beside other's unknown target"
