#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The suites that judge the crypto library as compiled code, its bench
# (Tests/host/libcc_kext_bench) and its constant-time suite (Tests/host/libcc_kext_ct),
# must compile it as it is shipped (ADR-762). Three things are checked, for x86_64
# and arm64:
#
#   - Tests/host/libcc_kext_bench/shipped-flags.txt holds what `forge flags` prints
#     for libcorecrypto and libcc_kext today, no more and no less;
#   - each suite, asked for its compile commands, compiles every unit of the
#     library with those code-generation flags and no other, in both of its lanes;
#   - a copy with another level is seen, so the comparison is not blind;
#   - a lane is left out, and said to be, for a compiler that refuses its flags;
#   - another tree (BENCH_TREE) is compiled with its own record when it has one.
#
# Each run works in a new directory (AGENTS.md).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
base=${BUILD_DIR:-$root/.scratch}/shipped-flags
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
record=$root/Tests/host/libcc_kext_bench/shipped-flags.txt
suites=(libcc_kext_bench libcc_kext_ct)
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

# suite_differs <suite> <record> <arch> <component> <forge's lines>: prints each
# unit the suite compiles with other code-generation flags than forge's, and the
# count of units it compiles at all.
suite_differs() {
    local suite=$1 file=$2 arch=$3 component=$4 lines=$5 unit words have want seen=0
    while read -r unit words; do
        [ -n "$unit" ] || continue
        seen=$((seen + 1))
        # shellcheck disable=SC2086 # the words of a command line
        have=$("$FORGE" flags --codegen $words)
        want=$(flags_of "$lines" "$unit")
        [ "$have" = "$want" ] || echo "$unit: the suite has \"$have\", forge \"$want\""
    done < <(BENCH_SHIPPED_FLAGS=$file BENCH_ARCH=$arch BENCH_LANE=${lane[$component]} \
        bash "$root/Tests/host/$suite/run.sh" --print-commands 2>"$work/print.log")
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

        for suite in "${suites[@]}"; do
            out=$(suite_differs "$suite" "$record" "$arch" "$component" "$want")
            check "$component $arch: the ${lane[$component]} lane of $suite is compiled otherwise than the library:
$(head -n 5 <<<"$out")" test "$out" = "units $unit_count"
        done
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
out=$(suite_differs libcc_kext_bench "$work/planted.txt" x86_64 libcorecrypto "$want")
check "a bench built with -O0 is not seen: $out" test "$(grep -c 'the suite has' <<<"$out")" -eq "$unit_count"

# A compiler that does not take the flags of a lane must not be asked to build
# it, whatever it calls itself: gcc run under the name clang answers --version
# with that name. The stand-in below does the same and refuses the one flag gcc
# lacks. The user lane, whose flags it takes, is still built.
mkdir -p "$work/other/bin"
cat >"$work/other/bin/clang" <<'EOF'
#!/usr/bin/env bash
for word in "$@"; do
    case $word in
    --version)
        echo "clang (stand-in) 14.0"
        exit 0
        ;;
    -mno-implicit-float)
        echo "clang: error: unrecognized command-line option '$word'" >&2
        exit 1
        ;;
    esac
done
exit 0
EOF
chmod +x "$work/other/bin/clang"
# lane_builds <lane>: whether the suites would build it with that compiler.
lane_builds() {
    (
        PATH=$work/other/bin:$PATH
        export BENCH_ARCH=x86_64
        # shellcheck source=Tests/host/libcc_kext_bench/shipped-flags.sh
        . "$root/Tests/host/libcc_kext_bench/shipped-flags.sh"
        shipped_load "$1" && shipped_lane_builds "$1"
    ) >"$work/lane-$1.log" 2>&1
}
check "the kernel lane is built by a compiler that refuses its flags" \
    test "$(lane_builds kernel && echo built)" = ""
check "the user lane is not built by a compiler that takes its flags: $(cat "$work/lane-user.log" 2>/dev/null)" \
    lane_builds user

# The comparison of two commits builds another tree (BENCH_TREE) with this
# tree's script. That tree is compiled with its own record, so a change of the
# shipped flags is a difference the comparison sees; a tree from before the
# record gets this tree's, and the bench says so.
mkdir -p "$work/before/Kernel/libcc_kext/src" "$work/before/Tests/host/libcc_kext_bench"
echo 'int before;' >"$work/before/Kernel/libcc_kext/src/one.c"
cp -R "$work/before" "$work/earlier"
echo 'libcorecrypto x86_64-graphyx * -ffreestanding -fno-builtin -Os' \
    >"$work/before/Tests/host/libcc_kext_bench/shipped-flags.txt"
# tree_commands <tree>: the bench's compile commands for that tree's sources.
tree_commands() {
    BENCH_TREE=$1 BENCH_ARCH=x86_64 BENCH_LANE=user \
        bash "$root/Tests/host/libcc_kext_bench/run.sh" --print-commands 2>"$work/tree.log"
}
# codegen_of <command line>: its code-generation flags, without the unit.
codegen_of() {
    local unit words
    read -r unit words <<<"$1"
    # shellcheck disable=SC2086 # the words of a command line
    "$FORGE" flags --codegen $words
}
out=$(tree_commands "$work/before")
check "a tree with a record of its own is not compiled with it: $out" \
    test "$(codegen_of "$out")" = "-ffreestanding -fno-builtin -Os"
out=$(tree_commands "$work/earlier")
check "a tree without a record is not compiled with this tree's: $out" \
    test "$(codegen_of "$out")" = "$(flags_of "$(recorded "$record" libcorecrypto x86_64-graphyx)" src/one.c)"
check "the bench does not say that a tree without a record got this tree's: $(cat "$work/tree.log")" \
    grep -q "has no record of its flags" "$work/tree.log"

echo "shipped-flags: $pass checks passed, $fail failed"
[ "$fail" -eq 0 ]
