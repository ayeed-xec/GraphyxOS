#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# powerd and the messages of other programs (ADR-1290): powerd's own sources, with the commands
# that build them for x86_64, run on this machine with the address and undefined sanitizers. The
# system around it is system.c. check.c sends known messages, and fuzz.c whatever the fuzzer
# thinks of.
#
# The sources are compiled for macOS, so that they see the same headers and types, to LLVM's own
# language. That is then made into objects for Linux: both systems call functions in the same way
# on x86_64. symbols.txt gives the functions that Linux has too the names of those in system.c.
#
# forge test sets FORGE to the forge that runs this script. POWERD_BUILD is a build directory with
# powerd in it, to do without a new one. FUZZ_SECONDS, FUZZ_JOBS and FUZZ_CORPUS make the fuzzer
# run longer, on more cores and from a corpus that is kept.
set -euo pipefail

if [ "$(uname -s)-$(uname -m)" != Linux-x86_64 ]; then
    echo "powerd: SKIP: the objects are for Linux on x86_64"
    exit 77
fi

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
root="$(cd "$here/../../.." && pwd -P)"
cc=${BLOCKS_CC:-clang}
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out="$(mktemp -d "$tests/powerd.XXXXXX")"
mkdir -p "$out/objects"

coverage=(-fsanitize=fuzzer-no-link)
if ! printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' |
    "$cc" -x c -fsanitize=address,undefined,fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    coverage=()
fi

build=${POWERD_BUILD:-}
if [ -z "$build" ]; then
    if [ -z "${FORGE:-}" ]; then
        echo "powerd: FORGE is not set (run through forge test)" >&2
        exit 1
    fi
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t x86_64-graphyx powerd >"$out/build.log" 2>&1; then
        tail -n 20 "$out/build.log" >&2
        echo "powerd: forge build -t x86_64-graphyx powerd failed" >&2
        exit 1
    fi
    build=$out/x86_64-graphyx
fi

# shellcheck disable=SC2054 # the commas belong to the flag
sanitize=(-fsanitize=address,undefined -fno-sanitize=alignment,function
    -fno-sanitize-recover=all)

# to_linux: LLVM's language for macOS on standard input, for Linux on standard output.
to_linux() {
    local line
    while IFS= read -r line; do
        case $line in
            'target datalayout = '*)
                printf '%s\n' "${line/e-m:o-/e-m:e-}"
                ;;
            'target triple = '*)
                echo 'target triple = "x86_64-unknown-linux-gnu"'
                break
                ;;
            *)
                printf '%s\n' "$line"
                ;;
        esac
    done
    cat
}

# compile <word...>: one of the commands that build powerd, for this machine.
compile() {
    local -a words=()
    local name='' code
    shift # the compiler
    while [ $# -gt 0 ]; do
        case $1 in
            -Os | -MD | -c) ;;
            -MF) shift ;;
            -o)
                shift
                name=${1//\//_}
                ;;
            *) words+=("$1") ;;
        esac
        shift
    done
    code=$out/objects/${name%.o}
    # Apple's sources have warnings that forge's flags turn off one by one; here all are off.
    (cd "$build" && "$cc" "${words[@]}" "${sanitize[@]}" -fno-stack-protector -D_FORTIFY_SOURCE=0 \
        -g -O1 -Xclang -disable-llvm-passes -w -S -emit-llvm -o "$code.macos.ll")
    to_linux <"$code.macos.ll" >"$code.ll"
    "$cc" -w -O1 "${sanitize[@]}" "${coverage[@]}" -c -o "$code.o" "$code.ll"
    llvm-objcopy --redefine-syms="$here/symbols.txt" "$code.o"
}

count=0
while read -ra command; do
    last=${command[*]: -1}
    case ${command[0]##*/}:$last in
        # system.c has this one: it reads the arguments as CoreFoundation's objects.
        *:powerd/gen/ObjectLog.c.o) ;;
        clang:powerd/*.o)
            compile "${command[@]}"
            count=$((count + 1))
            ;;
    esac
done < <(ninja -C "$build" -t commands powerd/powerd)
if [ "$count" -lt 20 ]; then
    echo "powerd: $count of powerd's sources found in the commands that build it" >&2
    exit 1
fi

# Most functions of the model answer without a look at what they were asked.
flags=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -D_GNU_SOURCE "${sanitize[@]}"
    -isystem "$root/Tests/host/cf_xpc_bridge/include")
"$cc" "${flags[@]}" "${coverage[@]}" -c -o "$out/system.o" "$here/system.c"
"$cc" "${flags[@]}" "${coverage[@]}" -o "$out/check" "$here/check.c" "$out/system.o" \
    "$out"/objects/*.o -lm

"$out/check"

if [ ${#coverage[@]} -eq 0 ]; then
    echo "powerd: PARTIAL SKIP: this clang has no fuzzer; the known messages passed"
    echo "powerd: all checks passed"
    exit 0
fi
"$cc" "${flags[@]}" -fsanitize=fuzzer -o "$out/fuzz" "$here/fuzz.c" "$out/system.o" \
    "$out"/objects/*.o -lm
corpus=${FUZZ_CORPUS:-$out/corpus}
mkdir -p "$corpus" "$out/found"
(cd "$out/found" && "$out/fuzz" -max_total_time="${FUZZ_SECONDS:-20}" -fork="${FUZZ_JOBS:-1}" \
    -max_len=900 -timeout=20 -dict="$here/fuzz.dict" "$corpus") >"$out/fuzz.log" 2>&1 || {
    tail -n 40 "$out/fuzz.log"
    ls "$out/found"
    exit 1
}
echo "powerd: all checks passed"
