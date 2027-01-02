#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for the circular data queue of IOKit.framework: Apple's IOCircularDataQueue.c and the
# header of xnu that holds its code, with our patch circular-queue-answers (ADR-1275). clang with
# the address and undefined sanitizers, and a fuzzer. Apple has the queue on arm64 only, so the
# file is built here as if this were one. FUZZ_SECONDS, FUZZ_JOBS and FUZZ_CORPUS make the fuzzer
# run longer, on more cores and from a corpus that is kept.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/iokit_circular.XXXXXX")"

clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
mkdir -p "$out/xnu/iokit/IOKit" "$out/include/IOKit"
cp "$root/Kernel/xnu/iokit/IOKit/IOCircularDataQueueImplementation.h" "$out/xnu/iokit/IOKit/"
for change in "$root"/Manifests/xnu/patches/circular-queue-answers/*.patch; do
    (cd "$out/xnu" && "$out/patchseries" -p 1 "$change")
done
cp "$out/xnu/iokit/IOKit/IOCircularDataQueueImplementation.h" \
    "$root/Kernel/xnu/iokit/IOKit/IOCircularDataQueue.h" "$root/Kernel/xnu/iokit/IOKit/IOReturn.h" \
    "$out/include/IOKit/"

inc=(-I "$here" -isystem "$here/include" -isystem "$here/../iokit_messages/include" -isystem "$out/include")
# -mcx16: the state of the queue is sixteen bytes that change at once.
# shellcheck disable=SC2054 # the commas belong to the flag
san=(-g -O1 -pthread -fblocks -fsanitize=address,undefined -fno-sanitize-recover=all)
warn=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
[ "$(uname -m)" != x86_64 ] || san+=(-mcx16)

build() { # <output> <flag> <our source>
    clang "${san[@]}" "$2" -std=gnu11 -w -D__arm64__=1 "${inc[@]}" -c -o "$1.o" \
        "$root/Frameworks/IOKitUser/IOCircularDataQueue.c"
    clang "${san[@]}" "$2" "${warn[@]}" "${inc[@]}" -o "$1" "$3" "$here/memory.c" "$1.o" -latomic
}
if [ -n "${FUZZ_OUT:-}" ]; then
    build "$out/fuzz" -fsanitize=fuzzer "$here/fuzz.c"
    mv "$out/fuzz" "$FUZZ_OUT/circular"
    echo "-max_len=512 -timeout=10" >"$FUZZ_OUT/circular.flags"
    exit 0
fi
build "$out/check" -fno-omit-frame-pointer "$here/check.c"
"$out/check"
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    build "$out/fuzz" -fsanitize=fuzzer "$here/fuzz.c"
    corpus=${FUZZ_CORPUS:-$out/corpus}
    mkdir -p "$corpus" "$out/found"
    (cd "$out/found" && "$out/fuzz" -max_total_time="${FUZZ_SECONDS:-10}" -fork="${FUZZ_JOBS:-1}" \
        -max_len=512 -timeout=10 "$corpus") >"$out/fuzz.log" 2>&1 || {
        tail -n 40 "$out/fuzz.log"
        ls "$out/found"
        exit 1
    }
    tail -n 1 "$out/fuzz.log"
else
    echo "iokit_circular: PARTIAL SKIP fuzzer: this clang has none"
fi
echo "iokit_circular: all checks passed"
