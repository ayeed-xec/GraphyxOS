#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host suite for what IOKitUser reads from other programs besides property lists, with our patch
# series (ADR-1275): the notification messages of IOKitLib.c and the shared queues of
# IODataQueueClient.c. clang with the address and undefined sanitizers, and a fuzzer for each.
# FUZZ_SECONDS, FUZZ_JOBS and FUZZ_CORPUS make the fuzzers run longer, on more cores and from
# corpora that are kept.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/iokit_messages.XXXXXX")"

clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
cp -R "$root/Frameworks/IOKitUser" "$out/src"
patches="$root/Manifests/IOKitUser/patches"
while read -r entry; do
    case $entry in
        '' | '#'*) continue ;;
    esac
    (cd "$out/src" && "$out/patchseries" -p 1 "$patches/$entry")
done <"$patches/series"

# IOKitLib.c from OSGetNotificationFromMessage up to IOServiceGetBusyStateAndTime, which both
# have their type on the line before.
before='' inside=0
while IFS= read -r line || [ -n "$line" ]; do
    case $line in
        'OSGetNotificationFromMessage('*) inside=1 ;;
        'IOServiceGetBusyStateAndTime('*) inside=2 && break ;;
    esac
    [ "$inside" = 1 ] && printf '%s\n' "$before"
    before=$line
done <"$out/src/IOKitLib.c" >"$out/cut.c"
if [ "$inside" != 2 ] || [ ! -s "$out/cut.c" ]; then
    echo "iokit_messages: IOKitLib.c does not have the functions where this suite looks for them" >&2
    exit 1
fi
{ echo '#include "messages.h"'; cat "$out/cut.c"; } >"$out/notifications.c"

mkdir -p "$out/include/IOKit"
cp "$root/Kernel/xnu/iokit/IOKit/OSMessageNotification.h" "$root/Kernel/xnu/iokit/IOKit/IOReturn.h" \
    "$root/Kernel/xnu/iokit/IOKit/IODataQueueShared.h" "$out/src/IODataQueueClient.h" "$out/include/IOKit/"

inc=(-I "$here" -isystem "$here/include" -isystem "$out/include" -isystem "$out/src")
# A message is aligned to four bytes, and Apple's 64-bit structures lie in it as they come.
# shellcheck disable=SC2054 # the commas belong to the flag
san=(-g -O1 -pthread -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all)
warn=(-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -Wmissing-prototypes)

# build <output> <Apple's file> <sanitizer, or - for none more> <our source...>
build() {
    local output=$1 apple=$2
    local more=()
    [ "$3" = - ] || more=("-fsanitize=$3")
    shift 3
    # Apple's files: their warnings are not ours.
    clang "${san[@]}" "${more[@]}" -std=gnu99 -w "${inc[@]}" -c -o "$output.o" "$apple"
    clang "${san[@]}" "${more[@]}" "${warn[@]}" "${inc[@]}" -o "$output" "$@" "$here/ports.c" "$output.o"
}

check() { # <name> <Apple's file> <our source...>
    local name=$1 apple=$2
    shift 2
    build "$out/check_$name" "$apple" - "$here/check_$name.c" "$@"
    "$out/check_$name"
}
fuzz() { # <name> <Apple's file> <our source...>
    local name=$1 apple=$2 corpus=${FUZZ_CORPUS:-$out/corpus}/$1
    shift 2
    mkdir -p "$corpus" "$out/found_$name"
    build "$out/fuzz_$name" "$apple" fuzzer "$here/fuzz_$name.c" "$@"
    (cd "$out/found_$name" && "$out/fuzz_$name" -max_total_time="${FUZZ_SECONDS:-10}" -fork="${FUZZ_JOBS:-1}" \
        -max_len=512 -timeout=10 "$corpus") || {
        ls "$out/found_$name"
        return 1
    }
}

if [ -n "${FUZZ_OUT:-}" ]; then
    build "$out/fuzz_messages" "$out/notifications.c" fuzzer "$here/fuzz_messages.c" "$here/deliver.c"
    build "$out/fuzz_queue" "$out/src/IODataQueueClient.c" fuzzer "$here/fuzz_queue.c"
    for name in messages queue; do
        mv "$out/fuzz_$name" "$FUZZ_OUT/$name"
        echo "-max_len=512 -timeout=10" >"$FUZZ_OUT/$name.flags"
    done
    exit 0
fi

parts=()
part() { # <name> <command...>
    local name=$1
    shift
    (set -e; "$@") >"$out/$name.log" 2>&1 &
    parts+=("$name:$!")
}
part check_messages check messages "$out/notifications.c" "$here/deliver.c"
part check_queue check queue "$out/src/IODataQueueClient.c"
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' | clang -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    part fuzz_messages fuzz messages "$out/notifications.c" "$here/deliver.c"
    part fuzz_queue fuzz queue "$out/src/IODataQueueClient.c"
else
    echo "iokit_messages: PARTIAL SKIP fuzzers: this clang has none"
fi
bad=0
for entry in "${parts[@]}"; do
    status=0
    wait "${entry##*:}" || status=$?
    tail -n 25 "$out/${entry%%:*}.log"
    if [ "$status" -ne 0 ]; then
        echo "iokit_messages: ${entry%%:*} failed with status $status" >&2
        bad=1
    fi
done
[ "$bad" = 0 ] || exit 1
echo "iokit_messages: all checks passed"
