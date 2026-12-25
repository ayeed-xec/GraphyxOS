#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build the stage-1 toolchain from the fetched llvm-project tree: clang with its
# resource headers, libclang, lld (all flavors, ld64.lld included), the LLVM
# tools in hash-tools.sh and compiler-rt's sanitizer and profile runtimes. The host compiler is clang itself, linking with lld and
# archiving with llvm-ar; cmake and ninja drive the build. No gcc, no binutils,
# no GNU make anywhere in the chain (SYSTEM-DESIGN.md S02 stage-1/D8, section
# 2.2 tooling boundary).
#
# usage: build.sh <src-dir> <install-dir> <obj-dir> [<jobs>]
#
# <src-dir> is a fetched llvm-project tree (Tools/toolchain/llvm/fetch.sh).
# <install-dir> receives bin/, include/ and lib/ with the stage-1 tools and
# tools.sha256 with the content hash of every file hash-tools.sh lists;
# <obj-dir> receives the cmake build tree and build.log. Both must be new or
# empty: nothing here deletes or overwrites files (AGENTS.md).

set -euo pipefail

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    echo "usage: $0 <src-dir> <install-dir> <obj-dir> [<jobs>]" >&2
    exit 2
fi

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SRC=$(cd "$1" && pwd)
for dir in "$2" "$3"; do
    if [ -n "$(ls -A "$dir" 2>/dev/null)" ]; then
        echo "error: $dir is not empty; build into a new directory" >&2
        exit 1
    fi
done
mkdir -p "$2" "$3"
INSTALL_DIR=$(cd "$2" && pwd -P)
OBJ=$(cd "$3" && pwd -P)
if [ "$#" -eq 4 ]; then
    JOBS=$4
else
    JOBS=$(nproc)
fi

# config.guess is pruned (VENDORS), so the host triple is given here, as the
# script would have printed it on the Linux hosts that build stage 1, and
# host-triple.cmake keeps configure from running the script (see there).
case "$(uname -sm)" in
    "Linux x86_64" | "Linux aarch64") HOST_TRIPLE="$(uname -m)-unknown-linux-gnu" ;;
    *)
        echo "error: stage 1 is built on x86_64 or aarch64 Linux, not $(uname -sm)" >&2
        exit 1
        ;;
esac

# The stage-1 tool set. These targets are what stage 2 and the forge build need;
# building exactly these keeps the build small and the provenance tight.
# clang-resource-headers puts stddef.h and the other compiler headers next to
# clang; without them nothing that includes a C header compiles.
COMPONENTS=(clang clang-resource-headers libclang libclang-headers lld llvm-ar llvm-nm
    llvm-symbolizer llvm-strip llvm-objdump llvm-lipo llvm-readtapi llvm-cov dsymutil)
# The installed names come from hash-tools.sh, the one list the recorded hashes
# and the `--verify` comparison both use.
mapfile -t INSTALLED < <(bash "$SCRIPT_DIR/hash-tools.sh" --list)

for tool in cmake ninja clang clang++ ld.lld llvm-ar llvm-ranlib; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: $tool is required for the stage-1 build but was not found on PATH" >&2
        exit 1
    fi
done
if ! command -v git >/dev/null 2>&1; then
    echo "error: git is required for the toolchain work but was not found on PATH" >&2
    exit 1
fi

if [ ! -d "$SRC/llvm" ] || [ ! -d "$SRC/clang" ] || [ ! -d "$SRC/lld" ]; then
    echo "error: $SRC does not look like a fetched llvm-project tree; run Tools/toolchain/llvm/fetch.sh first" >&2
    exit 1
fi

LOG="$OBJ/build.log"

# Both trees are mapped to fixed names so the build and the `--verify` rebuild,
# which sit in different directories, compile the same paths into the tools.
PREFIX_MAP="-ffile-prefix-map=$SRC=/llvm-project -ffile-prefix-map=$OBJ=/llvm-build"
# The runtimes are a second cmake build, made with the clang built here: it takes
# the prefix map from RUNTIMES_ARGS, and asks for the host triple again. The
# sanitizers turn line tables back on, for their .S files as well, so assembly
# needs the map too or asan's archives hold the run directory.
RUNTIMES_ARGS="-DCMAKE_C_FLAGS=-g0 $PREFIX_MAP;-DCMAKE_CXX_FLAGS=-g0 $PREFIX_MAP;-DCMAKE_ASM_FLAGS=-g0 $PREFIX_MAP"
RUNTIMES_ARGS="$RUNTIMES_ARGS;-DLLVM_HOST_TRIPLE=$HOST_TRIPLE;-DCMAKE_PROJECT_Runtimes_INCLUDE=$SCRIPT_DIR/host-triple.cmake"
COMPONENT_LIST=$(IFS=';' && printf '%s' "${COMPONENTS[*]}")

echo "llvm build: configuring (clang $(clang -dumpversion), ninja, $JOBS jobs)"
{
    cmake -G Ninja -S "$SRC/llvm" -B "$OBJ" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER=clang \
        -DCMAKE_CXX_COMPILER=clang++ \
        -DCMAKE_AR="$(command -v llvm-ar)" \
        -DCMAKE_RANLIB="$(command -v llvm-ranlib)" \
        -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
        -DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld \
        -DCMAKE_MODULE_LINKER_FLAGS=-fuse-ld=lld \
        -DCMAKE_C_FLAGS="-g0 $PREFIX_MAP" \
        -DCMAKE_CXX_FLAGS="-g0 $PREFIX_MAP" \
        -DCMAKE_INSTALL_PREFIX="$INSTALL_DIR" \
        -DCMAKE_PROJECT_LLVM_INCLUDE="$SCRIPT_DIR/host-triple.cmake" \
        -DLLVM_HOST_TRIPLE="$HOST_TRIPLE" \
        -DLLVM_ENABLE_PROJECTS="clang;lld" \
        -DLLVM_ENABLE_RUNTIMES=compiler-rt \
        -DRUNTIMES_CMAKE_ARGS="$RUNTIMES_ARGS" \
        -DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=ON \
        -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON \
        -DCOMPILER_RT_SANITIZERS_TO_BUILD=asan \
        -DCOMPILER_RT_BUILD_BUILTINS=OFF \
        -DCOMPILER_RT_BUILD_CTX_PROFILE=OFF \
        -DCOMPILER_RT_BUILD_GWP_ASAN=OFF \
        -DCOMPILER_RT_BUILD_LIBFUZZER=OFF \
        -DCOMPILER_RT_BUILD_MEMPROF=OFF \
        -DCOMPILER_RT_BUILD_ORC=OFF \
        -DCOMPILER_RT_BUILD_XRAY=OFF \
        -DLLVM_TARGETS_TO_BUILD="X86;AArch64;RISCV" \
        -DLLVM_DISTRIBUTION_COMPONENTS="$COMPONENT_LIST" \
        -DCLANG_DEFAULT_LINKER=lld \
        -DLLVM_ENABLE_ZLIB=OFF \
        -DLLVM_ENABLE_ZSTD=OFF \
        -DLLVM_ENABLE_LIBXML2=OFF \
        -DLLVM_ENABLE_LIBEDIT=OFF \
        -DLLVM_ENABLE_LIBPFM=OFF \
        -DLLVM_APPEND_VC_REV=OFF \
        -DLLVM_ENABLE_BINDINGS=OFF \
        -DLLVM_BUILD_RUNTIME=OFF \
        -DLLVM_BUILD_LLVM_DYLIB=OFF \
        -DLLVM_INCLUDE_TESTS=OFF \
        -DLLVM_INCLUDE_BENCHMARKS=OFF \
        -DLLVM_INCLUDE_EXAMPLES=OFF \
        -DLLVM_INCLUDE_DOCS=OFF \
        -DLLVM_ENABLE_ASSERTIONS=OFF \
        -DLLVM_USE_SPLIT_DWARF=OFF \
        -DLLVM_PARALLEL_COMPILE_JOBS="$JOBS" \
        -DLLVM_PARALLEL_LINK_JOBS=1
} >"$LOG" 2>&1

echo "llvm build: compiling stage-1 components (${COMPONENTS[*]}; log: $LOG)"
cmake --build "$OBJ" --parallel "$JOBS" --target "${COMPONENTS[@]}" runtimes >>"$LOG" 2>&1

echo "llvm build: installing into ${INSTALL_DIR}/bin"
cmake --build "$OBJ" --target install-distribution >>"$LOG" 2>&1
cmake --build "$OBJ" --target install-runtimes >>"$LOG" 2>&1

# Strip with the llvm-strip we just built, never binutils strip.
if [ -x "$INSTALL_DIR/bin/llvm-strip" ]; then
    "$INSTALL_DIR/bin/llvm-strip" "$INSTALL_DIR"/bin/clang "$INSTALL_DIR"/bin/clang++
fi

# hash-tools.sh fails on a file the build did not produce.
echo "llvm build: hashing installed tools"
bash "$SCRIPT_DIR/hash-tools.sh" "$INSTALL_DIR" >"$INSTALL_DIR/tools.sha256"

# Prove the tools run and are the versions we just built.
( cd "$INSTALL_DIR/bin" && ./clang --version && ./ld.lld --version && ./llvm-ar --version && ./llvm-nm --version && ./llvm-symbolizer --version ) >>"$LOG" 2>&1

for tool in "${INSTALLED[@]}"; do
    case "$tool" in
        bin/*)
            [ -x "$INSTALL_DIR/$tool" ] || {
                echo "error: stage-1 build installed $tool without the execute bit (see $LOG)" >&2
                exit 1
            }
            ;;
    esac
done

echo "llvm build: stage-1 tools built: ${INSTALLED[*]}"
