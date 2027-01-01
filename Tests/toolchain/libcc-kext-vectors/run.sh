#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds libcc_kext.a for x86_64 and arm64 as the kernel links it, and checks that the
# compiler put vector instructions only into the units whose source asks for them: one that
# includes the intrinsics. The kernel calls the others before it turns the vector unit on.
# The PRNG's spinning lock has to mask interrupts in the built archive too: an instruction
# that the assembler took for a comment is missing only there.
#
# Each run builds into a new directory (AGENTS.md).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
base=${BUILD_DIR:-$root/.scratch}/libcc-kext-vectors
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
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
    echo "libcc-kext-vectors: FORGE is not set (run through forge test)" >&2
    exit 1
}

# The units that may: src/modes/gcm.c is the member src_modes_gcm.c.o.
declare -A may=()
while IFS= read -r file; do
    file=${file#"$library/"}
    may[${file//\//_}.o]=1
done < <(grep -rlE '<([a-z]+intrin|arm_neon)\.h>' "$library/src")

for arch in x86_64 arm64; do
    BUILD_DIR=$work/$arch "$FORGE" --root "$root" build -t "$arch-graphyx" libcc_kext >"$work/$arch.log" 2>&1
    status=$?
    check "$arch: the archive builds: $(tail -n 5 "$work/$arch.log")" test "$status" -eq 0
    archive=$work/$arch/$arch-graphyx/libcc_kext/libcc_kext.a

    # Operands: %xmm0 to %zmm31 on x86_64; v0.16b, q0 and d0 on arm64.
    vector='%[xyz]mm[0-9]'
    [ "$arch" = x86_64 ] || vector='[[:space:],{[]([vV][0-9]+\.[0-9]*[a-z]|[qds][0-9]+([],[:space:]]|$))'
    member=
    with=0
    unasked=
    while IFS= read -r line; do
        case $line in
            *"file format"*)
                member=${line##*(}
                member=${member%%)*}
                seen=
                ;;
            *)
                [ -z "$seen" ] || continue
                seen=1
                if [ -n "${may[$member]:-}" ]; then with=$((with + 1)); else unasked+=" $member"; fi
                ;;
        esac
    done < <(llvm-objdump -d --no-show-raw-insn "$archive" | grep -E "file format|^ .*$vector")
    check "$arch: vector instructions in units that do not ask for them:$unasked" test -z "$unasked"
    check "$arch: the vector code is in the archive" test "$with" -gt 0

    # Each place that takes the PRNG's lock saves the interrupt state and then masks.
    save='[[:space:]]pushfq' mask='[[:space:]]cli([[:space:]]|$)'
    [ "$arch" = x86_64 ] || { save='mrs[[:space:]]+x[0-9]+, DAIF' mask='msr[[:space:]]+DAIFSet, #0x3'; }
    member=
    saved=0
    masked=0
    while IFS= read -r line; do
        if [[ $line == *"file format"* ]]; then
            member=${line##*(}
            member=${member%%)*}
        elif [ "$member" = src_rand_kprng.c.o ]; then
            if [[ $line =~ $save ]]; then saved=$((saved + 1)); fi
            # a mask counts only for the last state saved
            if [[ $line =~ $mask ]] && [ "$masked" -eq $((saved - 1)) ]; then masked=$saved; fi
        fi
    done < <(llvm-objdump -d --no-show-raw-insn "$archive" | grep -E "file format|$save|$mask")
    check "$arch: the PRNG masks interrupts at $masked of the $saved places that take its lock" \
        test "$saved" -gt 0 -a "$masked" -eq "$saved"
done

echo "libcc-kext-vectors: work in $work"
echo "libcc-kext-vectors: $pass checks passed, $fail failed"
[ "$fail" -eq 0 ]
