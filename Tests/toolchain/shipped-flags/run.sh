#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The bench of the crypto library (Tests/host/libcc_kext_bench) must be compiled as
# the library is shipped (ADR-762). Three things are checked, for x86_64 and arm64:
#
#   - Tests/host/libcc_kext_bench/shipped-flags.txt holds what `forge flags` prints
#     for libcorecrypto and libcc_kext today, no more and no less;
#   - the bench, asked for its compile commands, compiles every unit of the library
#     with those code-generation flags and no other, in both of its lanes;
#   - a copy with another level is seen, so the comparison is not blind.
#
# Each run works in a new directory (AGENTS.md).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
base=${BUILD_DIR:-$root/.scratch}/shipped-flags
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
bench=$root/Tests/host/libcc_kext_bench
record=$bench/shipped-flags.txt
library=$root/Kernel/libcc_kext

pass=0
fail=0
# check <description> <command...>: one counted check
check() {
    local what=$1
    shift
    if "$@"; then pass=$((pass + 1)); else
        fail=$((fail + 1))
        echo "FAIL: $what" >&2
    fi
}

[ -n "${FORGE:-}" ] || {
    echo "shipped-flags: FORGE is not set (run through forge test)" >&2
    exit 1
}

components=(libcorecrypto libcc_kext)
# The lane of the bench that is built like each component.
declare -A lane=([libcorecrypto]=user [libcc_kext]=kernel)
units=$(cd "$library" && find src -name '*.c' | sort)
unit_count=$(wc -l <<<"$units")

# recorded <file> <component> <target>: the lines of a record for one component.
recorded() {
    grep -E "^$2 $3 " "$1" || true
}

# flags_of <lines> <unit>: the flags `forge flags` lines give one unit.
flags_of() {
    local lines=$1 unit=$2 found
    found=$(grep -F " $unit " <<<"$lines " | head -n 1 || true)
    [ -n "$found" ] || found=$(grep -F ' * ' <<<"$lines" | head -n 1)
    cut -d' ' -f4- <<<"${found% }"
}

# bench_differs <record> <arch> <component> <forge's lines>: prints each unit the
# bench compiles with other code-generation flags than forge's, and the count of
# units it compiles at all.
bench_differs() {
    local file=$1 arch=$2 component=$3 lines=$4 unit words have want seen=0
    while read -r unit words; do
        [ -n "$unit" ] || continue
        seen=$((seen + 1))
        # shellcheck disable=SC2086 # the words of a command line
        have=$("$FORGE" flags --codegen $words)
        want=$(flags_of "$lines" "$unit")
        [ "$have" = "$want" ] || echo "$unit: the bench has \"$have\", forge \"$want\""
    done < <(BENCH_SHIPPED_FLAGS=$file BENCH_ARCH=$arch BENCH_LANE=${lane[$component]} \
        bash "$bench/run.sh" --print-commands 2>"$work/print.log")
    echo "units $seen"
}

for arch in x86_64 arm64; do
    target=$arch-graphyx
    for component in "${components[@]}"; do
        want=$(BUILD_DIR=$work/build "$FORGE" --root "$root" flags -t "$target" "$component" 2>"$work/forge.log")
        check "$component $arch: forge flags answers: $(tail -n 3 "$work/forge.log")" test -n "$want"
        have=$(recorded "$record" "$component" "$target")
        check "$component $arch: $record is not what forge flags prints now.
  recorded: ${have:-nothing}
  forge:    $want
  Write forge's lines into the file, and measure before a level changes (ADR-763)." \
            test "$want" = "$have"

        out=$(bench_differs "$record" "$arch" "$component" "$want")
        check "$component $arch: the ${lane[$component]} lane of the bench is compiled otherwise than the library:
$(head -n 5 <<<"$out")" test "$out" = "units $unit_count"
    done
done

# Nothing in the record but those lines.
lines=$(grep -cvE '^(#|$)' "$record" 2>/dev/null || true)
want_lines=0
for arch in x86_64 arm64; do
    for component in "${components[@]}"; do
        want_lines=$((want_lines + $(recorded "$record" "$component" "$arch-graphyx" | grep -c . || true)))
    done
done
check "$record has $lines lines, $want_lines of them for a component and target that are asked" \
    test "$lines" -eq "$want_lines"

# The plant: a record with another level must be seen as a difference.
while IFS= read -r line; do
    for level in -Os -O2 -O3; do line=${line/ $level/ -O0}; done
    printf '%s\n' "$line"
done <"$record" >"$work/planted.txt"
want=$(BUILD_DIR=$work/build "$FORGE" --root "$root" flags -t x86_64-graphyx libcorecrypto 2>>"$work/forge.log")
out=$(bench_differs "$work/planted.txt" x86_64 libcorecrypto "$want")
check "a bench built with -O0 is not seen: $out" test "$(grep -c 'the bench has' <<<"$out")" -eq "$unit_count"

echo "shipped-flags: $pass checks passed, $fail failed"
[ "$fail" -eq 0 ]
