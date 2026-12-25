#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The parity ratchet (cut G-1): our framework headers may gain
# `@interface` and `@protocol` declarations but never lose one. For every
# snapshot in Docs/spec/parity this runs `forge parity --check`, which counts the
# supply now and compares it with the stored names and counts. A category that
# shrank or a supplied name that disappeared is a failure; a demand count that
# grew in Apple's index is a warning, because the index is not ours to pin.
#
# Names and counts only: neither this gate nor the snapshots hold Apple prose.
# Runs under /bin/bash 3.2: no associative arrays, no mapfile, no ${var,,}.
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd) || exit 1
cd "$root" || exit 1

snapshots=$root/Docs/spec/parity
if [ ! -d "$snapshots" ]; then
    echo "error: $snapshots is missing; there is nothing to ratchet." >&2
    exit 1
fi

forge=${FORGE:-}
if [ -z "$forge" ]; then
    forge=$(command -v forge 2>/dev/null) || true
fi
if [ -z "$forge" ]; then
    run_dir=$root/build/parity
    mkdir -p "$run_dir" || exit 1
    run_dir=$(mktemp -d "$run_dir/run.XXXXXX") || exit 1
    echo "== building Tools/forge into $run_dir"
    if ! cargo build --offline --locked --manifest-path Tools/forge/Cargo.toml --target-dir "$run_dir" >&2; then
        echo "error: Tools/forge did not build; the parity gate cannot run." >&2
        exit 1
    fi
    forge=$run_dir/debug/forge
fi
if [ ! -x "$forge" ]; then
    echo "error: forge is not executable at '$forge'; set FORGE or install it." >&2
    exit 1
fi

if [ "$#" -gt 0 ]; then
    frameworks=("$@")
else
    frameworks=()
    for path in "$snapshots"/*.md; do
        [ -f "$path" ] || continue
        name=${path##*/}
        frameworks+=("${name%.md}")
    done
fi
if [ "${#frameworks[@]}" -eq 0 ]; then
    echo "error: no parity snapshots under $snapshots" >&2
    exit 1
fi

status=0
for framework in "${frameworks[@]}"; do
    case "$framework" in
        */* | -* | "")
            echo "error: '$framework' is not a framework name" >&2
            exit 1
            ;;
    esac
    if ! output=$("$forge" parity --framework "$framework" --check 2>&1); then
        printf '%s\n' "$output"
        echo "error: parity regressed for $framework; supply may not shrink (Docs/spec/parity/$framework.md)." >&2
        status=1
        continue
    fi
    case "$output" in
        *"parity: $framework: supply"*) ;;
        *)
            printf '%s\n' "$output"
            echo "error: forge parity said nothing about $framework; the check did not run." >&2
            status=1
            continue
            ;;
    esac
    printf '%s\n' "$output"
done

if [ "$status" -ne 0 ]; then
    echo "error: parity gate failed for at least one framework." >&2
    exit 1
fi
echo "parity gate: OK (${frameworks[*]})"

# The exact names of one pinned release, when the developer has that SDK. The
# index gives counts for whatever generation it currently serves (risk R-3 in
# Docs/design/08-frameworks.md); an installed SDK gives the names of one
# release. Nothing is written: the SDK is the developer's own copy, and only
# counts leave this script.
sdk=${MACOS_SDK:-}
if [ -n "$sdk" ]; then
    if [ ! -d "$sdk/System/Library/Frameworks" ]; then
        echo "error: MACOS_SDK=$sdk has no System/Library/Frameworks; it is not an SDK." >&2
        exit 1
    fi
elif command -v xcrun >/dev/null 2>&1; then
    sdk=$(xcrun --sdk macosx --show-sdk-path 2>/dev/null) || sdk=
fi
if [ -z "$sdk" ] || [ ! -d "$sdk/System/Library/Frameworks" ]; then
    echo "parity-sdk: no macOS SDK found (set MACOS_SDK); the exact-name diff did not run"
    exit 0
fi
if ! "$forge" parity --framework all --sdk "$sdk"; then
    echo "error: the exact-name diff against $sdk failed." >&2
    exit 1
fi
