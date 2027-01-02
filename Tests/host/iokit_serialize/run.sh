#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for the property list readers and writers of IOKitUser with our
# patch series (ADR-1275): clang with the address and undefined sanitizers, and a
# fuzzer. FUZZ_SECONDS, FUZZ_JOBS and FUZZ_CORPUS make the fuzzer run longer, on more cores
# and from a corpus that is kept.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/iokit_serialize.XXXXXX")"

# The build makes the parser with byacc, one of the stage-1 build tools.
byacc=$(command -v byacc || true)
if [ -z "$byacc" ]; then
    for candidate in "$root"/build/toolchain/buildtools-*/bin/byacc; do
        [ -x "$candidate" ] && byacc=$candidate
    done
fi
if [ -z "$byacc" ]; then
    echo "iokit_serialize: no byacc on PATH or under build/toolchain (forge bootstrap buildtools makes it)" >&2
    exit 1
fi
clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
cp -R "$root/Frameworks/IOKitUser" "$out/src"
patches="$root/Manifests/IOKitUser/patches"
while read -r entry; do
    case $entry in
        '' | '#'*) continue ;;
    esac
    (cd "$out/src" && "$out/patchseries" -p 1 "$patches/$entry")
done <"$patches/series"
(cd "$out" && "$byacc" -p IOCFUnserialize -o IOCFUnserialize.tab.c src/IOCFUnserialize.yacc)

mkdir -p "$out/include/IOKit" "$out/include/System/libkern" "$out/include/device"
cp "$out/src/IOCFSerialize.h" "$out/src/IOCFUnserialize.h" "$out/include/IOKit/"
cp "$root/Kernel/xnu/libkern/libkern/OSSerializeBinary.h" "$out/include/System/libkern/"
while read -r first second rest; do
    if [ "$first $second" = "#define IOKIT_SERVER_VERSION" ]; then
        echo "$first $second $rest" >"$out/include/device/device_types.h"
    fi
done <"$root/Kernel/xnu/osfmk/device/device_types.h"

inc=(-isystem "$here/include" -isystem "$out/include")
# shellcheck disable=SC2054 # the commas belong to the flag
san=(-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all)
warn=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -Wmissing-prototypes)

# build <output> <main source> [flag...]
build() {
    local output=$1 main=$2
    shift 2
    mkdir -p "$output.d"
    # Apple's files: their warnings are not ours.
    clang "${san[@]}" "$@" -std=gnu99 -w "${inc[@]}" -include "$here/darwin.h" -c -o "$output.d/write.o" "$out/src/IOCFSerialize.c"
    clang "${san[@]}" "$@" -std=gnu99 -w "${inc[@]}" -include "$here/darwin.h" -c -o "$output.d/read.o" "$out/IOCFUnserialize.tab.c"
    clang "${san[@]}" "$@" "${warn[@]}" "${inc[@]}" -o "$output" "$main" "$here/cf.c" "$output.d/write.o" "$output.d/read.o"
}

checks() {
    build "$out/check" "$here/check.c"
    "$out/check" 2>"$out/check.err" || { tail -n 30 "$out/check.err"; return 1; }
}
fuzz() {
    local corpus=${FUZZ_CORPUS:-$out/corpus}
    mkdir -p "$corpus" "$out/found" "$out/seeds"
    build "$out/seed" "$here/check.c"
    "$out/seed" "$out/seeds"
    build "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    (cd "$out/found" && "$out/fuzz" -max_total_time="${FUZZ_SECONDS:-10}" -fork="${FUZZ_JOBS:-1}" -max_len=2048 \
        -timeout=10 -close_fd_mask=3 -dict="$here/fuzz.dict" "$corpus" "$out/seeds") || {
        ls "$out/found"
        return 1
    }
}

if [ -n "${FUZZ_OUT:-}" ]; then
    mkdir "$FUZZ_OUT/serialize.seeds"
    build "$out/seed" "$here/check.c"
    "$out/seed" "$FUZZ_OUT/serialize.seeds" >"$out/seed.log" 2>&1
    build "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    mv "$out/fuzz" "$FUZZ_OUT/serialize"
    echo "-max_len=2048 -timeout=10 -close_fd_mask=3 -dict=$here/fuzz.dict" >"$FUZZ_OUT/serialize.flags"
    exit 0
fi

parts=()
part() { # <name> <command...>
    local name=$1
    shift
    (set -e; "$@") >"$out/$name.log" 2>&1 &
    parts+=("$name:$!")
}
part check checks
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    part fuzz fuzz
else
    echo "iokit_serialize: PARTIAL SKIP fuzzer: this clang has none"
fi
bad=0
for entry in "${parts[@]}"; do
    status=0
    wait "${entry##*:}" || status=$?
    tail -n 25 "$out/${entry%%:*}.log"
    if [ "$status" -ne 0 ]; then
        echo "iokit_serialize: ${entry%%:*} failed with status $status" >&2
        bad=1
    fi
done
[ "$bad" = 0 ] || exit 1
echo "iokit_serialize: all checks passed"
