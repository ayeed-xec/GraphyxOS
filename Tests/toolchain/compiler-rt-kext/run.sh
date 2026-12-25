#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The kernel builtins (Tools/toolchain/compiler-rt-kext.sh): the archive xnu's
# link names as -lcc_kext. kernel.c is compiled as xnu compiles kernel code
# and linked by the stage-1 ld64 with -static, for x86_64, arm64 and arm64e;
# the link must find the 128-bit division in the archive, by its path and by
# -lcc_kext with the entry as resource directory. Without the archive the
# same link must fail, which is what makes this test red when the component
# is missing rather than only green when it is there.
#
# Every check that can fail is counted; the last line is the count
# (test.toml's expect).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/toolchain/compiler-rt-kext
base=${BUILD_DIR:-$root/.scratch}/compiler-rt-kext
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

pass=0
fail=0
ok() {
    pass=$((pass + 1))
}
bad() {
    fail=$((fail + 1))
    echo "FAIL: $*" >&2
}
# check <description> <command...>: one counted check
check() {
    local what=$1
    shift
    if "$@"; then ok; else bad "$what"; fi
}

for tool in clang clang++ llvm-objdump llvm-nm llvm-lipo; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "compiler-rt-kext: $tool is not on PATH" >&2
        exit 1
    }
done

# Both entries are built on first use and found by their keys afterwards.
for entry in compiler-rt-kext ld64; do
    if ! bash "$root/Tools/toolchain/$entry.sh" >"$work/$entry.log" 2>&1; then
        cat "$work/$entry.log" >&2
        echo "compiler-rt-kext: Tools/toolchain/$entry.sh failed" >&2
        exit 1
    fi
done
archive=$(bash "$root/Tools/toolchain/compiler-rt-kext.sh" --print-archive)
overlay=${archive%/lib/darwin/libclang_rt.cc_kext.a}
LD64=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin)/ld64

check "the archive is where --print-archive says" test -f "$archive"
check "the licence is installed with it" test -f "$overlay/LICENSE.TXT"
read -r -a slices <<<"$(llvm-lipo -archs "$archive" 2>&1)"
check "universal: x86_64 arm64 arm64e (got: ${slices[*]})" test "${slices[*]}" = "x86_64 arm64 arm64e"

# contains <text> <file>
contains() {
    grep -q -F -e "$1" "$2"
}

# flags_of <slice>: how xnu compiles kernel code for it (makedefs/MakeInc.def).
flags_of() {
    case $1 in
        x86_64) echo "--target=x86_64-graphyx-macosx -mkernel -msoft-float" ;;
        arm64) echo "--target=arm64-graphyx-macosx -mkernel" ;;
        arm64e) echo "--target=arm64-graphyx-macosx -arch arm64e -mkernel" ;;
    esac
}

for slice in x86_64 arm64 arm64e; do
    read -r -a flags <<<"$(flags_of "$slice")"

    # What the slice defines and what it leaves undefined: everything it
    # calls is in it, except panic(), which the kernel has.
    llvm-nm --arch="$slice" --defined-only -g -j "$archive" 2>/dev/null |
        grep '^_' | LC_ALL=C sort -u >"$work/$slice.defined"
    llvm-nm --arch="$slice" -u -j "$archive" 2>/dev/null |
        grep '^_' | LC_ALL=C sort -u >"$work/$slice.undefined"
    outside=$(LC_ALL=C comm -13 "$work/$slice.defined" "$work/$slice.undefined" | tr '\n' ' ')
    # The profile runtime sources call memcpy and memset, which the kernel
    # provides beside panic (xnu's libkern/string.c exports both).
    check "$slice: only _memcpy, _memset and _panic come from outside (got: $outside)" test "$outside" = "_memcpy _memset _panic "
    for symbol in ___udivti3 ___umodti3 ___divti3 ___modti3 ___udivmodti4 ___multi3 \
        ___popcountdi2 ___adddf3 ___muldf3 ___floatundidf ___fixunsdfdi; do
        check "$slice: defines $symbol" grep -q -x -e "$symbol" "$work/$slice.defined"
    done

    clang "${flags[@]}" -O2 -c "$here/kernel.c" -o "$work/kernel.$slice.o" 2>"$work/cc.$slice.err" ||
        bad "$slice: kernel.c does not compile: $(cat "$work/cc.$slice.err")"
    llvm-nm -u -j "$work/kernel.$slice.o" >"$work/kernel.$slice.undefined" 2>&1
    check "$slice: kernel.c calls ___udivti3" contains ___udivti3 "$work/kernel.$slice.undefined"

    link() { # <output> <more arguments...>
        local output=$1
        shift
        clang++ "${flags[@]}" -nostdlib "--ld-path=$LD64" -Wl,-Z -Wl,-static -Wl,-e,_start \
            -o "$output" "$work/kernel.$slice.o" "$@"
    }

    # By path, the form the kernel build uses.
    if link "$work/kernel.$slice" "$archive" >"$work/link.$slice.log" 2>&1; then ok; else
        bad "$slice: link with the archive: $(cat "$work/link.$slice.log")"
    fi
    check "$slice: the link says nothing" test ! -s "$work/link.$slice.log"
    llvm-nm "$work/kernel.$slice" >"$work/kernel.$slice.names" 2>&1
    check "$slice: ___udivti3 is in the image" contains " ___udivti3" "$work/kernel.$slice.names"
    check "$slice: nothing is left undefined" test -z "$(llvm-nm -u "$work/kernel.$slice" 2>&1)"

    # By -lcc_kext, with the entry as the resource directory of the link.
    link "$work/kernel.$slice.driver" -resource-dir "$overlay" -lcc_kext -### \
        >"$work/driver.$slice.log" 2>&1
    check "$slice: the driver expands -lcc_kext to the archive" \
        contains "\"$archive\"" "$work/driver.$slice.log"
    # ld64 derives LC_UUID from the image and the output's file name, so the
    # second image has the same name in a directory of its own.
    mkdir -p "$work/lcc"
    if link "$work/lcc/kernel.$slice" -resource-dir "$overlay" -lcc_kext \
        >"$work/lcc.$slice.log" 2>&1; then ok; else
        bad "$slice: link with -lcc_kext: $(cat "$work/lcc.$slice.log")"
    fi
    check "$slice: -lcc_kext gives the same image" cmp -s "$work/kernel.$slice" "$work/lcc/kernel.$slice"

    # Without the archive the driver drops -lcc_kext silently and the link
    # fails on the division.
    mkdir -p "$work/empty-resource-dir"
    if link "$work/kernel.$slice.none" -resource-dir "$work/empty-resource-dir" -lcc_kext \
        >"$work/none.$slice.log" 2>&1; then
        bad "$slice: the link succeeded without the builtins"
    else ok; fi
    check "$slice: the failure names ___udivti3" contains "___udivti3" "$work/none.$slice.log"
done

echo "compiler-rt-kext: work in $work"
echo "compiler-rt-kext: $pass checks passed, $fail failed"
[ "$fail" -eq 0 ]
