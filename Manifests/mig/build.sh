#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build mig and migcom from the pristine bootstrap_cmds tree plus the patch
# series. byacc and patchseries come from the stage-1 build tools (`forge bootstrap`),
# never from the host's package manager.
#
# usage: build.sh --out <dir> [--cflag <flag>]... [--smoke]
#
#   --out <dir>     where work/, bin/mig and libexec/migcom go; <dir>/work must
#                   not exist yet or be empty, since nothing here deletes files
#   --cflag <flag>  one extra flag for the migcom compile; repeatable
#   --smoke         run mig over Tests/fixtures/mig/trivial.defs after the build
#
# BYACC and PATCHSERIES name the tools when they are not on PATH.
#
# The installed mig preprocesses for --target=<arch>-graphyx-macosx<v> when it is
# given -arch <arch>, <v> being Tools/forge/deployment-version. Given neither
# -arch nor -target, clang preprocesses for the host it runs on (Linux), not
# for Darwin: a .defs file that tests __APPLE__ or the arch reads differently,
# so callers that build for a Darwin target pass -arch.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
VENDORED="$ROOT/Tools/mig/migcom.tproj"
PATCHES="$SCRIPT_DIR/patches"
SHIM="$SCRIPT_DIR/include"
BYACC=${BYACC:-byacc}
PATCHSERIES=${PATCHSERIES:-patchseries}

usage() {
    echo "usage: $0 --out <dir> [--cflag <flag>]... [--smoke]" >&2
    exit 2
}

OUT=""
SMOKE=0
EXTRA_CFLAGS=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        --out)
            [ "$#" -ge 2 ] || usage
            mkdir -p "$2"
            OUT="$(cd "$2" && pwd)"
            shift
            ;;
        --cflag)
            [ "$#" -ge 2 ] || usage
            EXTRA_CFLAGS+=("$2")
            shift
            ;;
        --smoke) SMOKE=1 ;;
        *) usage ;;
    esac
    shift
done
[ -n "$OUT" ] || usage
WORK="$OUT/work"
if [ -n "$(ls -A "$WORK" 2>/dev/null)" ]; then
    echo "error: $WORK is not empty; give --out a new directory for each build" >&2
    exit 1
fi

for tool in "$BYACC" "$PATCHSERIES" clang; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: $tool not found; build the stage-1 tools with 'forge bootstrap'" >&2
        echo "       and put build/toolchain/buildtools-<key>/bin on PATH" >&2
        exit 1
    }
done

TAG=""
while IFS= read -r line; do
    case "$line" in
        "* Tag: "*) TAG="${line#\* Tag: }" ;;
    esac
done <"$SCRIPT_DIR/PROVENANCE"
if [ -z "$TAG" ]; then
    echo "error: no 'Tag:' line in Manifests/mig/PROVENANCE" >&2
    exit 1
fi
DEPLOYMENT=""
read -r DEPLOYMENT <"$ROOT/Tools/forge/deployment-version" || true
if ! [[ $DEPLOYMENT =~ ^[0-9]+(\.[0-9]+)*$ ]]; then
    echo "error: Tools/forge/deployment-version holds '$DEPLOYMENT', not a version such as 26.5" >&2
    exit 1
fi

mkdir -p "$WORK" "$OUT/bin" "$OUT/libexec"
cp -R "$VENDORED" "$WORK/migcom.tproj"

# The series file is the order; a patch on disk that the series does not name
# is never applied.
cd "$WORK"
applied=0
while IFS= read -r entry; do
    case "$entry" in
        "" | "#"*) continue ;;
    esac
    [ -f "$PATCHES/$entry" ] || {
        echo "error: patches/series names $entry, which does not exist" >&2
        exit 1
    }
    echo "== applying $entry"
    "$PATCHSERIES" -p1 "$PATCHES/$entry" || {
        echo "error: $entry does not apply to the pristine tree; fix the series" >&2
        exit 1
    }
    applied=$((applied + 1))
done <"$PATCHES/series"
[ "$applied" -gt 0 ] || {
    echo "error: patches/series names no patch" >&2
    exit 1
}

# The installed mig carries the version, so it needs nothing from the tree.
driver=$(<"$WORK/migcom.tproj/mig.sh")
[[ $driver == *'-graphyx-macosx@DEPLOYMENT_VERSION@"'* ]] || {
    echo "error: mig.sh builds its target triple without @DEPLOYMENT_VERSION@ (03-mig-sh-linux-port.patch)" >&2
    exit 1
}
driver=${driver//'macosx@DEPLOYMENT_VERSION@'/macosx$DEPLOYMENT}

cd "$WORK/migcom.tproj"
"$BYACC" -d -b y parser.y
cp "$SCRIPT_DIR/scanner/lexxer.c" lexxer.c

# lld is what the pinned Linux image links with. A macOS host has no lld, and
# clang there drives the system ld64, which is the same compiler and the same
# mig either way, so the flag is only passed when lld is there to take it.
LINKER=()
command -v ld.lld >/dev/null 2>&1 && LINKER=(-fuse-ld=lld)

# -Werror is safe because the image pins clang; a bump clears new warnings by patch.
clang ${LINKER[@]+"${LINKER[@]}"} -O2 -g0 -std=gnu11 -Wall -Werror \
    ${EXTRA_CFLAGS[@]+"${EXTRA_CFLAGS[@]}"} \
    -I"$SHIM" \
    -DMIG_VERSION="\"$TAG\"" \
    -o "$WORK/migcom" \
    y.tab.c lexxer.c \
    mig.c error.c global.c header.c routine.c server.c \
    statement.c string.c type.c user.c utils.c

install -m 0755 "$WORK/migcom" "$OUT/libexec/migcom"
printf '%s\n' "$driver" >"$WORK/mig"
install -m 0755 "$WORK/mig" "$OUT/bin/mig"
echo "== installed: $OUT/bin/mig, $OUT/libexec/migcom"

if [ "$SMOKE" -eq 1 ]; then
    mkdir -p "$WORK/smoke"
    if ! "$OUT/bin/mig" \
        -I"$SHIM" \
        -I"$ROOT/Kernel/xnu/osfmk" \
        -header "$WORK/smoke/trivial.h" \
        -user "$WORK/smoke/trivialUser.c" \
        -server "$WORK/smoke/trivialServer.c" \
        "$ROOT/Tests/fixtures/mig/trivial.defs" 2>"$WORK/smoke/stderr" ||
        grep -qE '(^|: )(fatal )?error:' "$WORK/smoke/stderr"; then
        cat "$WORK/smoke/stderr" >&2
        echo "error: mig smoke: the preprocessor or migcom reported an error" >&2
        exit 1
    fi
    for f in trivial.h trivialUser.c trivialServer.c; do
        [ -s "$WORK/smoke/$f" ] || {
            echo "error: mig smoke produced an empty $f" >&2
            exit 1
        }
    done
    echo "== mig smoke OK: trivial.defs -> trivial.h, trivialUser.c, trivialServer.c"
fi
