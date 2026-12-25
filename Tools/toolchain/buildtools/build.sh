#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build the stage-1 build tools that are not LLVM: byacc, bmake and unifdef from
# their fetched pins, patchseries, mkfat and elf2pe from our sources, and mig/migcom
# by Manifests/mig/build.sh with the byacc and patchseries built here (SYSTEM-DESIGN.md S02).
# The clang and lld on PATH compile them (in CI, the cached stage-1 LLVM
# component); nothing runs configure, make, bison or flex.
#
# usage: build.sh <install-dir> <obj-dir>
#
# The fetched trees must already be in build/vendor/{byacc,bmake,unifdef}
# (fetch.sh). <install-dir> receives bin/, libexec/ and tools.sha256, and
# <obj-dir> the intermediate files. Both must be new or empty: nothing here
# deletes files (AGENTS.md).

set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <install-dir> <obj-dir>" >&2
    exit 2
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
for dir in "$1" "$2"; do
    if [ -n "$(ls -A "$dir" 2>/dev/null)" ]; then
        echo "error: $dir is not empty; build into a new directory" >&2
        exit 1
    fi
done
mkdir -p "$1" "$2"
OUT="$(cd "$1" && pwd -P)"
OBJ="$(cd "$2" && pwd -P)"
BYACC_SRC="$ROOT/build/vendor/byacc"
BMAKE_SRC="$ROOT/build/vendor/bmake"
UNIFDEF_SRC="$ROOT/build/vendor/unifdef"
CHIMERA_SRC="$ROOT/build/vendor/chimerautils"

for tool in clang ld.lld; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: $tool is required to build the stage-1 build tools" >&2
        exit 1
    }
done
for src in "$BYACC_SRC/main.c" "$BMAKE_SRC/main.c" "$UNIFDEF_SRC/unifdef.c"; do
    [ -f "$src" ] || {
        echo "error: $src is missing; fetch the tree first (fetch.sh)" >&2
        exit 1
    }
done

mkdir -p "$OUT/bin" "$OUT/libexec" "$OBJ/unifdef" "$OBJ/bmake" "$OBJ/config"

# The prefix maps keep the checkout, install and object paths out of the
# binaries, so a rebuild elsewhere (--verify) produces the same bytes.
MAPS=("-ffile-prefix-map=$ROOT=/src" "-ffile-prefix-map=$OUT=/out" "-ffile-prefix-map=$OBJ=/obj")
CC=(clang -O2 -g0 -fuse-ld=lld "${MAPS[@]}")

echo "buildtools: patchseries, mkfat, elf2pe"
OURS=(-std=gnu11 -Wall -Wextra -Werror)
"${CC[@]}" "${OURS[@]}" -o "$OUT/bin/patchseries" "$ROOT/Manifests/mig/patchseries.c"
"${CC[@]}" "${OURS[@]}" -o "$OUT/bin/mkfat" "$ROOT/Boot/mkfat/mkfat.c"
"${CC[@]}" "${OURS[@]}" -o "$OUT/bin/elf2pe" "$ROOT/Boot/elf2pe/elf2pe.c"

# byacc comes after patchseries: its skeleton is patched (byacc/patches/series)
# into a copy in the object directory, applied with the patchseries just built.
echo "buildtools: byacc"
PATCHSERIES="$OUT/bin/patchseries" bash "$SCRIPT_DIR/byacc/build.sh" \
    "$BYACC_SRC" "$OUT/bin/byacc" "$OBJ/byacc"

# bmake needs nothing from byacc; it comes after it only so the order of the
# tools that do not depend on each other stays stable.
echo "buildtools: bmake"
bash "$SCRIPT_DIR/bmake/build.sh" "$BMAKE_SRC" "$OUT/bin/bmake" "$OBJ/bmake"

# unifdef's version.h comes from a git-describe script upstream; the pin is the
# version, so write it from VENDORS.
echo "buildtools: unifdef"
mapfile -t pin < <(bash "$SCRIPT_DIR/vendor-pin.sh" unifdef)
# shellcheck disable=SC2016 # $Version$ is an RCS keyword, not a variable
printf '"@(#) $Version: %s $\\n"\n' "${pin[1]}" >"$OBJ/unifdef/version.h"
"${CC[@]}" -I"$OBJ/unifdef" -I"$UNIFDEF_SRC" -o "$OUT/bin/unifdef" "$UNIFDEF_SRC/unifdef.c"

# config needs byacc on PATH (its parser) but nothing from the other tools, so
# it comes after byacc for that reason alone.
echo "buildtools: config"
BYACC="$OUT/bin/byacc" PATH="$OUT/bin:$PATH" \
    bash "$SCRIPT_DIR/config/build.sh" \
    "$ROOT/Kernel/xnu/SETUP/config" "$OUT/bin/config" "$OBJ/config"

echo "buildtools: sed, awk"
BYACC="$OUT/bin/byacc" bash "$SCRIPT_DIR/chimerautils/build.sh" \
    "$CHIMERA_SRC" "$OUT/libexec/bsdutils" "$OBJ/chimerautils"

echo "buildtools: mig"
mig_cflags=()
for map in "${MAPS[@]}"; do
    mig_cflags+=(--cflag "$map")
done
BYACC="$OUT/bin/byacc" PATCHSERIES="$OUT/bin/patchseries" \
    bash "$ROOT/Manifests/mig/build.sh" --out "$OBJ/mig" "${mig_cflags[@]}" \
    >"$OBJ/mig.log" 2>&1 || {
    cat "$OBJ/mig.log" >&2
    exit 1
}
install -m 0755 "$OBJ/mig/bin/mig" "$OUT/bin/mig"
install -m 0755 "$OBJ/mig/libexec/migcom" "$OUT/libexec/migcom"

bash "$SCRIPT_DIR/hash-tools.sh" "$OUT" >"$OUT/tools.sha256"
echo "buildtools: built $(bash "$SCRIPT_DIR/hash-tools.sh" --list | tr '\n' ' ')"
