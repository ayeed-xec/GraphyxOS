#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The way of a message from another program into CoreFoundation objects: libxpc's own
# reader, the bridge of CoreFoundation (ADR-1284), and powerd's checks of what came out
# (ADR-1288), with the address and undefined sanitizers and a fuzzer. Mach, dispatch and
# launchd are the model of Tests/host/libxpc_behaviour, CoreFoundation is the strict stand-in
# beside this script. FUZZ_SECONDS, FUZZ_JOBS and FUZZ_CORPUS make the fuzzer
# run longer, on more cores and from a corpus that is kept.
# With FUZZ_OUT set it only builds the fuzzer into that folder, for Tools/ci/fuzz-run.sh.
set -euo pipefail

if [ "$(uname -s)" != Linux ]; then
    # The model stands in for headers that a Mac has of its own.
    echo "cf_xpc_bridge: SKIP: the Mach model builds on Linux only"
    exit 0
fi

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
model="$root/Tests/host/libxpc_behaviour"
library="$root/Libraries/libxpc"
cc=${BLOCKS_CC:-clang}
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/cf_xpc_bridge.XXXXXX")"
inc="$out/include"
mkdir -p "$inc/servers" "$inc/sys" "$inc/IOKit/ps" "$inc/IOKit/pwr_mgt" "$inc/CoreFoundation"

cp "$root/Manifests/Libc/include/servers/bootstrap.h" "$inc/servers/"
cp "$root/Manifests/Libc/include/bootstrap_priv.h" "$inc/"
cp "$root/Manifests/liblaunch-headers/include/"{vproc,vproc_priv,reboot2}.h "$inc/"
cp "$root/Tests/host/shutdown_cmds/include/sys/reboot.h" "$inc/sys/"

# The names of the properties, as the headers of IOKit have them. The rest of those headers
# needs more of CoreFoundation than the stand-in has.
power="$root/Frameworks/IOKitUser/pwr_mgt.subproj"
sources="$root/Frameworks/IOKitUser/ps.subproj"
{
    echo '#pragma once'
    while read -r word name value; do
        case "$word $name $value" in
            '#define kIO'*' CFSTR("'* | '#define kIO'*' "'*)
                echo "#undef $name"
                echo "#define $name $value"
                ;;
        esac
    done < <(cat "$power"/{IOPMLib,IOPMLibPrivate,IOPMKeys}.h "$sources"/{IOPSKeys,IOPSKeysPrivate}.h \
        "$root/Services/PowerManagement/common/CommonLib.h")
} >"$inc/power_keys.h"
for header in IOKit/IOKitLib IOKit/ps/IOPSKeys IOKit/ps/IOPSKeysPrivate IOKit/pwr_mgt/IOPM \
    IOKit/pwr_mgt/IOPMKeys IOKit/pwr_mgt/IOPMLib IOKit/pwr_mgt/IOPMLibPrivate CommonLib; do
    echo '#include "power_keys.h"' >"$inc/$header.h"
done
# The bridge includes two headers of CoreFoundation's own, and its own one comes as a patch.
echo '#include <CoreFoundation/CoreFoundation.h>' >"$inc/CFInternal.h"
echo '#include <CoreFoundation/CoreFoundation.h>' >"$inc/CoreFoundation/CFNumber_Private.h"
clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$out/patchseries" "$root/Manifests/mig/patchseries.c"
(cd "$out" && ./patchseries -p 1 "$root/Manifests/CoreFoundation/patches/0019-cfxpcbridge.patch")
cp "$out/Sources/CoreFoundation/internalInclude/CFXPCBridge.h" "$inc/"

# shellcheck disable=SC2054 # the commas belong to the flag
flags=(-std=gnu11 -O1 -g -fblocks -Wall -Wextra -Werror -Wshadow -D_GNU_SOURCE
    -fsanitize=address,undefined -fno-sanitize-recover=all
    -I"$here" -I"$model" -I"$model/include" -I"$inc" -isystem "$here/include" -I"$library/src" -I"$library/include"
    -I"$root/Manifests/PowerManagement/src"
    '-DCF_ASSUME_NONNULL_BEGIN=' '-DCF_ASSUME_NONNULL_END=' '-DCF_EXTERN_C_BEGIN='
    '-DCF_EXTERN_C_END=' '-DCF_EXPORT=extern')

# build <output> <main source> [flag...]
build() {
    local output=$1 main=$2 file object
    local -a objects=()
    shift 2
    mkdir -p "$output.d"
    for file in "$library"/src/*.c; do
        object="$output.d/libxpc-${file##*/}.o"
        "$cc" "${flags[@]}" "$@" -Dpthread_create=task_thread_create -Ddlopen=model_dlopen \
            -Ddlsym=model_dlsym -Dmalloc=library_malloc -Dcalloc=library_calloc \
            -Drealloc=library_realloc -Dstrdup=library_strdup -c -o "$object" "$file"
        objects+=("$object")
    done
    for file in "$model"/{mach,dispatch,launchd,dyld}.c "$here/cf.c" "$here/read.c" "$main" \
        "$root/Manifests/PowerManagement/src/MessageShape.c" \
        "$root/Manifests/CoreFoundation/src/CFXPCBridge.m"; do
        object="$output.d/${file##*/}.o"
        # The bridge has no Objective-C in it; CoreFoundation builds all its files as such.
        "$cc" "${flags[@]}" "$@" -include stdlib.h -x c -c -o "$object" "$file"
        objects+=("$object")
    done
    "$cc" "${flags[@]}" "$@" -o "$output" "${objects[@]}" -lpthread -lm
}

checks() {
    mkdir -p "$out/seeds"
    build "$out/check" "$here/check.c"
    "$out/check" "$out/seeds"
}
fuzz() {
    local corpus=${FUZZ_CORPUS:-$out/corpus}
    mkdir -p "$corpus" "$out/found"
    build "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    (cd "$out/found" && "$out/fuzz" -max_total_time="${FUZZ_SECONDS:-10}" -fork="${FUZZ_JOBS:-1}" \
        -max_len=2048 -timeout=10 -close_fd_mask=3 -dict="$here/fuzz.dict" "$corpus" "$out/seeds") \
        >"$out/fuzz.log" 2>&1 || {
        tail -n 25 "$out/fuzz.log"
        ls "$out/found"
        return 1
    }
}

if [ -n "${FUZZ_OUT:-}" ]; then
    mkdir "$FUZZ_OUT/bridge.seeds"
    build "$out/seed" "$here/check.c"
    "$out/seed" "$FUZZ_OUT/bridge.seeds" >"$out/seed.log" 2>&1
    build "$out/fuzz" "$here/fuzz.c" -fsanitize=fuzzer
    mv "$out/fuzz" "$FUZZ_OUT/bridge"
    echo "-max_len=2048 -timeout=10 -close_fd_mask=3 -dict=$here/fuzz.dict" >"$FUZZ_OUT/bridge.flags"
    exit 0
fi

checks
if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return n == 0 ? 0 : (int)*d;}\n' |
    "$cc" -x c -fsanitize=fuzzer -o "$out/fuzz-probe" - >/dev/null 2>&1; then
    fuzz
else
    echo "cf_xpc_bridge: PARTIAL SKIP fuzzer: this clang has none"
fi
echo "cf_xpc_bridge: all checks passed"
