#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Every CI gate of SYSTEM-DESIGN.md 5.6 except the boot smokes (CI's boot job
# runs those), in one place, meant to run inside the gates target of
# Tools/ci/Containerfile. Everything is compiled and linked by the stage-1
# LLVM component, which `forge bootstrap llvm` builds into build/toolchain/<key>/
# (CI restores it from the cache). CI runs this script; so can anyone with the
# image and that directory:
#
#   docker run --rm -v "$PWD:/src" -w /src graphyx-gates \
#       Tools/ci/gates.sh build/toolchain/<key> <range>
#
# usage: gates.sh <stage-1 LLVM directory> <commit-range> [part]
#        (the range holds the commits whose messages are checked)
#
# Parts (ADR-871). Without a part, or with `all`, every step runs in the order
# of this file, as before. CI gives each of its parallel jobs one part:
#
#   checks          lints, rule gates, loader units, cargo tests, forge's own commands
#   tests:I/N       shard I of N of `forge test` (I from 0), as
#                   Tools/ci/test-shards.sh spreads the tests by their measured time
#   tree            the whole-tree build of both targets, the export lists, codesign
#   kernel-x86_64   xnu, its kexts and the boot images for x86_64
#   kernel-arm64    the same for arm64
#
# Every step stands in one `if part <names>; then` block that ends at `fi # part`,
# and belongs to the parts the block names; `setup` blocks build what every part
# needs and run in each. The bodies keep their indentation, so a change to a step
# reads as that change alone. Tools/ci/check-ci-parts.sh holds this file and
# .github/workflows/ci.yml to it: no step outside a block, and CI runs every part.

set -euo pipefail
step_name=start
trap 'code=$?; echo "error: gates.sh line $LINENO exited $code in step $step_name: $BASH_COMMAND" >&2' ERR

usage() {
    echo "usage: $0 <stage-1 LLVM directory> <commit-range> [all|checks|tests:I/N|tree|kernel-x86_64|kernel-arm64]" >&2
    exit 2
}
if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    usage
fi
LLVM=$1
RANGE=$2
PART=${3:-all}
shard_index=0
shard_count=1
case $PART in
    all | checks | tree | kernel-x86_64 | kernel-arm64) ;;
    tests:*)
        [[ ${PART#tests:} =~ ^([0-9]+)/([1-9][0-9]*)$ ]] || usage
        shard_index=${BASH_REMATCH[1]}
        shard_count=${BASH_REMATCH[2]}
        [ "$shard_index" -lt "$shard_count" ] || usage
        ;;
    *) usage ;;
esac
part_name=${PART%%:*}
# part NAME...: true when this run does the steps of one of the parts named.
part() {
    local name
    [ "$part_name" != all ] || return 0
    for name in "$@"; do
        if [ "$name" = setup ] || [ "$name" = "$part_name" ]; then
            return 0
        fi
    done
    return 1
}
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

step() {
    step_name=$1
    printf '\n== %s\n' "$*"
}

if part setup; then
step "stage-1 LLVM ($LLVM)"
# stage1-llvm-bin.sh checks that every stage-1 tool is there and executable,
# so with its bin first on PATH each one resolves to stage 1.
llvm_bin=$(Tools/ci/stage1-llvm-bin.sh "$LLVM")
PATH="$llvm_bin:$PATH"
clang --version

step "Rust is the version rust-toolchain.toml names"
# A while loop rather than a case inside $(...): bash 3.2, which macOS still
# ships as /bin/bash, cannot parse that, and this script must at least parse
# locally. sed is out of the question: Tools/ci/check-host-tools.sh bans it in
# command position (ADR-17).
want=''
while IFS= read -r line; do
    case $line in
    'channel = "'*'"')
        want=${line#channel = \"}
        want=${want%\"}
        break
        ;;
    esac
done <rust-toolchain.toml
have=$(rustc --version)
case "$have" in
    "rustc $want "*) echo "$have" ;;
    *)
        echo "error: image $have, rust-toolchain.toml $want" >&2
        exit 1
        ;;
esac

step "stage-1 build tools (byacc, unifdef, patchseries, mkfat, elf2pe, mig)"
Tools/toolchain/buildtools.sh
bin=$(Tools/toolchain/buildtools.sh --print-bin)
PATH="$bin:$PATH"
for tool in byacc unifdef patchseries mig; do
    [ "$(command -v "$tool")" = "$bin/$tool" ] || {
        echo "error: $tool resolves to $(command -v "$tool"), not stage 1" >&2
        exit 1
    }
done

# dyld and libdyld link with Apple's ld64 (ADR-133), and forge looks it up on PATH.
# The entry's tools are named ld64 and cctools-*, never ld, so clang does not
# pick one up by itself. The xnu step below reuses the same cache entry.
step "stage-1 Apple linker (ld64)"
Tools/toolchain/ld64.sh
PATH="$PATH:$(Tools/toolchain/ld64.sh --print-bin)"
fi # part

if part checks; then
step "lint the CI and boot scripts"
step "byacc's skeleton survives a three-argument realloc macro (S02)"
Tests/toolchain/byacc-realloc/run.sh

for f in Tools/ci/*.sh Tools/toolchain/*.sh Tools/toolchain/*/*.sh Tests/gates/*.sh Tests/tools/run.sh Tests/tools/*/*.sh Tests/forge/*/*.sh Tests/probes/run.sh Tests/boot/*.sh Tests/boot/t0/run.sh Tests/boot/disk/build.sh Tests/boot/apfswrite/*.sh Tools/tcsign/*.sh Tools/objctest/*.sh Tests/host/tcsign/*.sh Tests/host/efi-variables/*.sh Tests/host/cfi-flash/*.sh Tests/host/nvram-rules/*.sh Tests/host/objctest/*.sh Tests/toolchain/*/*.sh Tests/host/libcc_kext_bench/*.sh Tests/host/libcc_kext_ct/run.sh Tests/iig/*.sh Tests/kexts/*/*.sh Manifests/mig/tests/*.sh Manifests/libfirehose_kernel/*.sh Tools/xnu-setup/*.sh Manifests/xnu-headers/*.sh Manifests/Libc-headers/*.sh Tests/userland/*/*.sh Boot/*.sh Kernel/make.sh Kernel/kext.sh Kernel/families.sh Boot/mkmanifest/*.sh Tests/host/boot_manifest/*.sh Tests/host/libcc_kext_units.sh; do
    bash -n "$f"
done
shellcheck Tools/ci/*.sh Tools/toolchain/*.sh Tools/toolchain/*/*.sh Tests/gates/*.sh Tests/tools/run.sh Tests/tools/*/*.sh Tests/forge/*/*.sh Tests/probes/run.sh Tests/boot/*.sh Tests/boot/t0/run.sh Tests/boot/disk/build.sh Tests/boot/apfswrite/*.sh Tools/tcsign/*.sh Tools/objctest/*.sh Tests/host/tcsign/*.sh Tests/host/efi-variables/*.sh Tests/host/cfi-flash/*.sh Tests/host/nvram-rules/*.sh Tests/host/objctest/*.sh Tests/toolchain/*/*.sh Tests/host/libcc_kext_bench/*.sh Tests/host/libcc_kext_ct/run.sh Tests/iig/*.sh Tests/kexts/*/*.sh Manifests/mig/tests/*.sh Manifests/libfirehose_kernel/*.sh Tools/xnu-setup/*.sh Manifests/xnu-headers/*.sh Manifests/Libc-headers/*.sh Tests/userland/*/*.sh Boot/*.sh Kernel/make.sh Kernel/kext.sh Kernel/families.sh Boot/mkmanifest/*.sh Tests/host/boot_manifest/*.sh Tests/host/libcc_kext_units.sh

step "say whether this clang has the libFuzzer runtime"
Tools/ci/fuzzer-runtime.sh

step "the parts of this script and the boot groups are all run by CI (ADR-871)"
Tools/ci/check-ci-parts.sh
bash Tests/gates/check-ci-parts-test.sh
bash Tests/gates/run-plan-test.sh
bash Tests/gates/changed-jobs-test.sh
bash Tests/gates/probes-compile-test.sh
bash Tests/gates/test-shards-test.sh
bash Tests/gates/boot-group-test.sh
Tools/ci/check-doc-readers.sh
bash Tests/gates/run-mode-test.sh
bash Tests/gates/fuzz-run-test.sh

step "host-tool, SPDX, format, layout and commit-subject gates"
Tools/ci/check-host-tools.sh
Tools/ci/check-spdx.sh
Tools/ci/check-format.sh
Tools/ci/check-layout.sh
Tools/ci/check-kext-ids.sh
Tools/ci/check-crate-licenses.sh
Tools/ci/check-vendored-licenses.sh
Tools/ci/check-licence-notices.sh
Tools/ci/check-corecrypto-contract.sh
Tools/ci/check-commit-subjects.sh "$RANGE"

step "framework sources build for arm64, x86_64 and riscv64"
Tools/ci/check-arch.sh

step "string substrate: a compiled literal is read by CFString"
Tests/apps/cf-string/run-host.sh

step "host-tool tests"
Tests/tools/run.sh

step "bench-compare: a slowdown fails, one odd run does not"
bash Tests/gates/bench-compare-test.sh

step "bench-floor: a median ratio under its stored floor must fail"
bash Tests/gates/bench-floor-test.sh

step "bench-baseline: a commit that was never judged is not compared with"
bash Tests/gates/bench-baseline-test.sh

step "check-bti: a global arm64 function without a landing pad must fail"
bash Tests/gates/check-bti-test.sh
step "kext-binary: a kext whose code cannot be found must fail"
bash Tests/gates/kext-binary-test.sh


step "boot loader: malformed ELF is refused"
Tests/boot/elf-parse.sh

step "boot loader: malformed Mach-O is refused"
Tests/boot/macho-parse.sh

step "boot loader: the command line is the firmware's, not a built-in one"
Tests/boot/cmdline.sh

step "boot loader: only a well-formed ACPI MCFG names the PCI window"
Tests/boot/acpi-mcfg.sh
Tests/boot/pci-host.sh

step "boot loader: the arm64 board's NVRAM store is chosen as the kernel chooses it"
Tests/boot/nvram-store.sh

step "boot loader: boot_args.Video is the firmware's GOP mode (S04)"
Tests/boot/video.sh

step "boot tests: a line the kernel cut on the console is read as one line"
Tests/boot/serial-text-test.sh

step "boot tests: a machine is stopped at the end of a line"
Tests/boot/until-test.sh

step "boot loader: ExitBootServices retries without boot services"
Tests/boot/exit-boot.sh

step "boot loader: placement, arena, runtime regions, frequencies and seed (S04)"
Tests/boot/handoff-units.sh

step "boot scripts: firmware folders come from the environment"
Tests/boot/firmware-dir.sh
fi # part

# AGENTS.md: a run builds into a new directory and reuses none, so cargo
# writes into one of its own under BUILD_DIR (or build/). forge has no such
# option: S01 has it write <build>/<target>/build.ninja, where <build> is
# BUILD_DIR or build/ in the tree it builds, so the forge builds below update
# <build>/<arch>-graphyx as ninja does, and the checks read build.ninja there.
build_root=${BUILD_DIR:-$ROOT/build}
case $build_root in
    /*) ;;
    *) build_root=$ROOT/$build_root ;;
esac
out_base=$build_root/gates
mkdir -p "$out_base"
cargo_out=$(mktemp -d "$out_base/run.XXXXXX")

if part checks; then
step "boot loader: the qemu virt fdt becomes the virtboard apple device tree"
BOOT_BUILD_DIR="$out_base" bash Tests/boot/fdt-adt.sh

step "forge: tests, lints"
cargo test --locked --manifest-path Tools/forge/Cargo.toml --target-dir "$cargo_out/forge"
cargo clippy --locked --manifest-path Tools/forge/Cargo.toml --target-dir "$cargo_out/forge" --all-targets -- -D warnings

step "kernelcache: tests, lints (ADR-84)"
cargo test --locked --manifest-path Tools/kernelcache/Cargo.toml --target-dir "$cargo_out/kernelcache"
cargo clippy --locked --manifest-path Tools/kernelcache/Cargo.toml --target-dir "$cargo_out/kernelcache" --all-targets -- -D warnings
fi # part

if part setup; then
# S02: forge links statically against musl, so no glibc is linked into it
# (GAP-08). Every gate below runs this binary, not a glibc build.
step "forge is a static musl binary"
cargo build --locked --release --target x86_64-unknown-linux-musl --manifest-path Tools/forge/Cargo.toml --target-dir "$cargo_out/forge"
FORGE="$cargo_out/forge/x86_64-unknown-linux-musl/release/forge"
kind=$(file -b "$FORGE")
case "$kind" in
    *"static-pie linked"* | *"statically linked"*) echo "$FORGE: $kind" ;;
    *)
        echo "error: $FORGE is not static: $kind" >&2
        exit 1
        ;;
esac
fi # part

if part tests; then
step "forge test: every test.toml but the qemu ones ($PART)"
# Every test.toml but the qemu ones: the boot job runs the smokes, and a smoke
# run here as well would boot the same kernel twice per push. forge test has no
# kind filter, so the names are read from the manifests; a new test is picked
# up without a change here. Tests/tools (host-tools) runs the host-tool tests
# and Tests/gates/planted.sh. testspec.sh reads TOML as forge does and stops on
# a spec it cannot read, so `kind = 'script'` is not dropped.
# shellcheck disable=SC1091
. Tools/ci/testspec.sh
mapfile -t manifests < <(git ls-files -- ':(glob)Tests/**/test.toml')
names=$(testspec_names qemu "${manifests[@]}")
# boot-t0 is left out here by name: the xnu step runs Tests/boot/t0/run.sh
# itself and keeps the x86_64 image in build/gates/xnu-boot/t0/ for the boot job.
names=$(printf '%s\n' "$names" | grep -vx 'boot-t0' || true)
[ -n "$names" ] || {
    echo "error: no test.toml under Tests/ names a test to run" >&2
    exit 1
}
mapfile -t tests <<<"$names"
# test_shards gives every name one shard, by the time the test took before
# (Tools/ci/test-weights.txt), so the shards together are the list, no two share
# a name, and they take about as long as each other (ADR-874). Each test still
# builds into a directory of its own: a shard changes which job runs a test,
# never how.
if [ "$part_name" = tests ]; then
    # shellcheck disable=SC1091
    . Tools/ci/test-shards.sh
    test_shards "$shard_count" "${tests[@]}"
    mapfile -t sorted < <(printf '%s\n' "${tests[@]}" | LC_ALL=C sort)
    tests=()
    planned=0
    for name in "${sorted[@]}"; do
        if [ "${shard_of[$name]}" -eq "$shard_index" ]; then
            tests+=("$name")
            planned=$((planned + weight_of[$name]))
        fi
    done
    echo "shard $shard_index of $shard_count: ${#tests[@]} of ${#sorted[@]} tests, about $((planned / 60)) minutes"
    [ "${#tests[@]}" -gt 0 ] || {
        echo "error: shard $PART has no test: more shards than tests" >&2
        exit 1
    }
fi
# clang takes its target from the name it is run by, so these links are the
# cross compilers of the libcc_kext arm64 and riscv64 suites; there is no GCC.
mkdir "$cargo_out/cross"
for triple in aarch64-linux-gnu riscv64-linux-gnu; do
    ln -s "$llvm_bin/clang" "$cargo_out/cross/$triple-clang"
done
PATH="$PATH:$cargo_out/cross" CC_AARCH64=aarch64-linux-gnu-clang CC_RISCV64=riscv64-linux-gnu-clang \
    "$FORGE" test "${tests[@]}"
fi # part

if part checks; then
step "parity ratchet: our headers do not shrink against Docs/spec/parity"
FORGE="$FORGE" Tools/ci/check-parity.sh

# ADR-36: the build tools' manifests name buildtools.sh as their recipe; forge
# runs it (a cache hit after the build-tools step). LLVM's recipe needs the stage0
# image, so the gates do not run it.
step "forge builds the stage-1 build tools from their manifests"
"$FORGE" build -t host byacc unifdef

step "commands whose tool is not built yet exit 3"
not_built() {
    local code=0
    "$FORGE" "$@" || code=$?
    [ "$code" -eq 3 ] || {
        echo "error: forge $* exited $code, expected 3 (E-NOT-BUILT)" >&2
        exit 1
    }
}
not_built symbolicate
not_built build -t riscv64-graphyx
not_built build sdk

step "vendored trees match their pins"
# forge checks HEAD's tree id against VENDORS, which an uncommitted edit does not
# change; the shell check reads the working tree as well (WP1.3).
Tools/ci/check-xnu-pristine.sh
"$FORGE" vendors check

step "libcorecrypto_static links freestanding for arm64 and x86_64"
# libcorecrypto_static is the only component built with CCGLUE_FREESTANDING and
# no libSystem behind it, so an undefined symbol there is a link failure CI cannot
# see until the whole-tree build reaches it.
Tools/ci/check-libcorecrypto-link.sh
fi # part

# The programs run in the boot job (Tests/boot/smoke-userland.sh); the assertion
# checks their format. xnu is built by Kernel/make.sh, not forge (ADR-69), so the whole-tree build has no
# error. Each link output must pass the assertion, which forge prints as a
# "mach-o ok" line. The outputs expected are the link edges forge wrote into
# build.ninja, so a new component needs no change here.
tree_build() {
    local arch=$1 code out errors linked checked problems unchecked unlinked problem
    code=0
    out=$("$FORGE" build -t "$arch-graphyx" 2>&1) || code=$?
    printf '%s\n' "$out"
    errors=$(grep '^error' <<<"$out" || true)
    linked=$(while read -r word path rule _; do
        if [ "$word" = build ] && [[ $rule == link_* ]]; then
            printf '%s\n' "${path%:}"
        fi
    done <"$build_root/$arch-graphyx/build.ninja" | sort)
    checked=$(grep '^mach-o ok: ' <<<"$out" | while read -r _ _ path _; do
        printf '%s\n' "$path"
    done | sort)
    problems=()
    [ "$code" -eq 0 ] || problems+=("exit status $code, expected 0")
    [ -z "$errors" ] || problems+=("errors were: $errors")
    [ -n "$linked" ] || problems+=("build.ninja has no link edge")
    unchecked=$(comm -23 <(printf '%s\n' "$linked") <(printf '%s\n' "$checked"))
    [ -z "$unchecked" ] || problems+=("linked but not checked: ${unchecked//$'\n'/ }")
    unlinked=$(comm -13 <(printf '%s\n' "$linked") <(printf '%s\n' "$checked"))
    [ -z "$unlinked" ] || problems+=("checked but not a link edge: ${unlinked//$'\n'/ }")
    if [ "${#problems[@]}" -ne 0 ]; then
        for problem in "${problems[@]}"; do
            printf 'error: forge build -t %s-graphyx: %s\n' "$arch" "$problem" >&2
        done
        exit 1
    fi
}

if part tree; then
step "forge build of the whole tree, which runs the S02 Mach-O assertion after every link"
for arch in x86_64 arm64; do
    tree_build "$arch"
done

step "CoreFoundation exports match Docs/spec/CoreFoundation-exports.md on both targets"
Tools/ci/exports.sh --build-dir "$build_root"

step "Foundation exports match Docs/spec/Foundation-exports.md and its link stub"
Tools/ci/foundation-exports.sh --build-dir "$build_root"

step "libedit exports match Docs/spec/libedit-exports.md and hide Libraries/libedit/unexports"
bash Tools/ci/libedit-exports.sh --build-dir "$build_root"

step "libc++ and libc++abi export exactly the names of LLVM's ABI lists"
bash Tools/ci/libcxx-exports.sh --build-dir "$build_root"

step "libobjc exports exactly the names of Docs/spec/libobjc-exports.md and of its link stub"
bash Tools/ci/objc-exports.sh --build-dir "$build_root"

step "forge codesign embeds an ad-hoc signature and --verify recomputes its pages"
# Sign a copy of what the whole-tree build just linked: a real link output, with
# the build's own copies left as linked. A flipped byte then has to make
# --verify fail, or its page check is a rubber stamp.
macho=$(while read -r word path rule _; do
    if [ "$word" = build ] && [[ $rule == link_* ]]; then
        printf '%s\n' "$build_root/x86_64-graphyx/${path%:}"
        break
    fi
done <"$build_root/x86_64-graphyx/build.ninja")
[ -n "$macho" ] || {
    echo "error: no link output under $build_root/x86_64-graphyx to sign" >&2
    exit 1
}
signed=$(mktemp -d)/$(basename "$macho")
cp "$macho" "$signed"
"$FORGE" codesign --identifier org.graphyx.gates "$signed"
"$FORGE" codesign --verify "$signed"
printf '\377' | dd of="$signed" bs=1 seek=200 conv=notrunc status=none
if "$FORGE" codesign --verify "$signed" 2>/dev/null; then
    echo "error: forge codesign --verify accepted a tampered page" >&2
    exit 1
fi
fi # part

# The kernelcache tool, built once in a run: its refusals are checked with it,
# and the kernel parts pack the boot collections with it.
KC=''
build_kc() {
    local kc_out
    [ -z "$KC" ] || return 0
    kc_out=$(mktemp -d "$out_base/kernelcache.XXXXXX")
    cargo build --locked --manifest-path Tools/kernelcache/Cargo.toml --target-dir "$kc_out/cargo"
    KC=$kc_out/cargo/debug/kernelcache
}

if part checks; then
step "kernelcache refuses input it cannot put in a collection"
# The boot smoke builds and boots a real collection; here only the refusals are
# cheap enough for the gates: an ELF, and a missing output.
build_kc
kc_out=$(dirname "$(dirname "$(dirname "$KC")")")
if "$KC" -o "$kc_out/out" "$KC" 2>/dev/null; then
    echo "error: kernelcache accepted an ELF member" >&2
    exit 1
fi
if "$KC" "$KC" 2>/dev/null; then
    echo "error: kernelcache wrote no-named output" >&2
    exit 1
fi
fi # part

# The APFS root (ADR-186), in two steps like T0's above and below. The program has to
# be signed before the trust cache that lists it is; the images hold the signed one.
# Both read the names the loop below sets for the architecture it is at.
sign_apfsroot() {
    bash Tests/boot/apfsroot/build.sh program "$arch" "$tc_run/apfsroot"
    "$FORGE" codesign --identifier org.graphyx.apfsroot "$tc_run/apfsroot"
    apfsroot_cdhash=$("$FORGE" codesign --cdhash "$tc_run/apfsroot")
    bash Tests/boot/apfswrite/build.sh program "$arch" "$tc_run/apfswrite"
    "$FORGE" codesign --identifier org.graphyx.apfswrite "$tc_run/apfswrite"
    apfswrite_cdhash=$("$FORGE" codesign --cdhash "$tc_run/apfswrite")
}
build_apfs() {
    apfs_out=$boot_out/apfs.kext
    FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
        --kernel-framework "$kframework" \
        --xnu-src "$xnu_src" \
        --src Kernel/Extensions/apfs/src \
        --library-src Kernel/libapfs/src --include Kernel/libapfs/include \
        --plist Kernel/Extensions/apfs/Info.plist \
        --private-first --cflag -Wframe-larger-than=2560 \
        --out "$apfs_out"
    Boot/mkapfs/build.sh --out "$tc_run/mkapfs"
    bash Tests/boot/apfsroot/build.sh image "$tc_run/apfsroot" "$tc_run/mkapfs" \
        "$boot_out/apfs/plain.img"
    bash Tests/boot/apfsroot/build.sh image "$tc_run/apfsroot" "$tc_run/mkapfs" \
        "$boot_out/apfs/packed.img" -z
    # The root of Tests/boot/smoke-apfs-write.sh, which goes on a disk (ADR-223).
    bash Tests/boot/apfswrite/build.sh image "$tc_run/apfswrite" "$tc_run/mkapfs" \
        "$boot_out/apfs/write.img"
}

# The disk (ADR-201): Apple's PCI and storage families, and on them our host bridge
# and NVMe controller; the network (ADR-380) and the display (ADR-610) alike. Kexts
# that name a family's classes build with its headers.
build_families() {
    families=$(mktemp -d "$out_base/families.XXXXXX")/$arch
    FORGE="$FORGE" bash Kernel/families.sh --arch "$arch" \
        --kernel-framework "$kframework" \
        --xnu-src "$xnu_src" \
        --iig "$iig" \
        --out "$families"
}
# family_kext NAME: one of our kexts that stands on a family, into $boot_out.
family_kext() {
    local extra=()
    [ "$1" = IO82574L ] && extra=(--cflag -D__PRIVATE_SPI__)
    # What a kext and its framework both read.
    [ -d "Kernel/Extensions/$1/include" ] && extra+=(--include "Kernel/Extensions/$1/include")
    FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
        --kernel-framework "$kframework" \
        --xnu-src "$xnu_src" \
        --families "$families/include" --private-first "${extra[@]}" \
        --src "Kernel/Extensions/$1/src" \
        --plist "Kernel/Extensions/$1/Info.plist" \
        --out "$boot_out/${1%-kext}.kext"
}
sign_disk() {
    bash Tests/boot/disk/build.sh program "$arch" "$tc_run/disk"
    "$FORGE" codesign --identifier org.graphyx.disk "$tc_run/disk"
    disk_cdhash=$("$FORGE" codesign --cdhash "$tc_run/disk")
}
build_disk() {
    local name
    build_families
    family_kext ECAMHostBridge
    family_kext IONVMeFamily
    family_kext IO82574L
    family_kext GOPFramebuffer
    family_kext VirtIOGPU
    family_kext IOSurface-kext # its framework has the name (ADR-660)
    family_kext AppleUSBXHCI
    FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" --kernel-framework "$kframework" \
        --xnu-src "$xnu_src" --private-first \
        --src Tests/kexts/usbstop/src --plist Tests/kexts/usbstop/Info.plist \
        --out "$boot_out/USBStop.kext"
    disk_kexts=("$families/IOPCIFamily.kext" "$families/IOStorageFamily.kext"
        "$families/IONetworkingFamily.kext"
        "$boot_out/ECAMHostBridge.kext" "$boot_out/IONVMeFamily.kext"
        "$boot_out/IO82574L.kext" "$families/IOGraphicsFamily.kext"
        "$boot_out/GOPFramebuffer.kext" "$boot_out/VirtIOGPU.kext"
        "$boot_out/IOSurface.kext"
        "$families/IOHIDFamily.kext" "$families/IOHIDEventDriver.kext"
        "$families/IOHIDEventDriverSafeBoot.kext" "$boot_out/AppleUSBXHCI.kext")
    for name in IOUSBFamily AppleUSBHub IOUSBCompositeDriver IOUSBHIDDriver \
        IOUSBHIDDriverSafeBoot AppleUSBMergeNub IOUSBUserClient; do
        disk_kexts+=("$families/$name.kext")
    done
    # The root that Tests/boot/smoke-disk.sh starts. It needs the mkapfs of build_apfs.
    bash Tests/boot/disk/build.sh image "$tc_run/disk" "$tc_run/mkapfs" "$boot_out/disk.img"
}

# The kernel's half of the pthread library, from a copy that takes the patch series
# of Manifests/Pthread (ADR-205). The copy stays out of $boot_out: CI uploads that folder as
# another user, who cannot read what mktemp -d makes.
build_pthread() {
    local entry copy
    pthread_out=$boot_out/Pthread.kext
    copy=$(mktemp -d "$out_base/pthread.XXXXXX")
    cp -R Libraries/libpthread/kern "$copy/kern"
    while read -r entry; do
        case $entry in
            '' | '#'*) continue ;;
        esac
        (cd "$copy" && patchseries -p 1 "$ROOT/Manifests/Pthread/patches/$entry")
    done <Manifests/Pthread/patches/series
    FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
        --kernel-framework "$kframework" \
        --xnu-src "$xnu_src" \
        --src "$copy/kern" \
        --plist Kernel/Extensions/Pthread/Info.plist \
        --module pthread \
        --include Libraries/libpthread --include Libraries/libpthread/include \
        --include Libraries/libpthread/private --private-first \
        --define __PTHREAD_EXPOSE_INTERNALS__=1 --cflag -Wno-int-conversion \
        --out "$pthread_out"
}

# The file system in memory (ADR-200), for /tmp and the like.
build_tmpfs() {
    tmpfs_out=$boot_out/tmpfs.kext
    FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
        --kernel-framework "$kframework" \
        --xnu-src "$xnu_src" \
        --src Kernel/Extensions/tmpfs/src \
        --include Kernel/Extensions/tmpfs/include \
        --plist Kernel/Extensions/tmpfs/Info.plist \
        --private-first --cflag -Wframe-larger-than=2560 \
        --out "$tmpfs_out"
}

# The root of dynamically linked programs (ADR-187): forge builds the image and
# signs what is in it, and every code directory hash it wrote goes into the trust
# cache, or the kernel refuses that program or library.
build_userland() {
    local report hash _
    report=$("$FORGE" image -t "$arch-graphyx" userland 2>&1) || {
        printf '%s\n' "$report" >&2
        exit 1
    }
    # The compiler's warnings may come first, more than bash can search in time.
    report=$(tail -n 1 <<<"$report")
    printf '%s\n' "$report"
    userland=${report##* Mach-O files, }
    userland=${userland%/root.img}
    [ -f "$userland/root.img" ] || {
        echo "error: forge image wrote no userland image for $arch" >&2
        exit 1
    }
    userland_cdhashes=()
    while read -r hash _; do
        userland_cdhashes+=("$hash")
    done <"$userland/cdhashes"
    # What an image trusts without making it part of the system (ADR-790): this
    # function starts the list, and the ones after it add to it.
    user_cdhash_args=()
    while read -r hash _; do
        user_cdhash_args+=(--user-cdhash "$hash")
    done <"$userland/user-cdhashes"
    cp "$userland/root.img" "$boot_out/userland.img"

    report=$("$FORGE" image -t "$arch-graphyx" launchd 2>&1) || {
        printf '%s\n' "$report" >&2
        exit 1
    }
    report=$(tail -n 1 <<<"$report")
    printf '%s\n' "$report"
    launchd_root=${report##* Mach-O files, }
    launchd_root=${launchd_root%/root.img}
    [ -f "$launchd_root/root.img" ] || {
        echo "error: forge image wrote no launchd image for $arch" >&2
        exit 1
    }
    launchd_cdhashes=()
    while read -r hash _; do
        launchd_cdhashes+=("$hash")
    done <"$launchd_root/cdhashes"
    while read -r hash _; do
        user_cdhash_args+=(--user-cdhash "$hash")
    done <"$launchd_root/user-cdhashes"
    cp "$launchd_root/root.img" "$boot_out/launchd.img"
}

# The roots whose process 1 is a test: one that draws (Tests/boot/smoke-display.sh, ADR-616), one
# that shares surfaces (Tests/boot/smoke-iosurface.sh, ADR-660), one that runs a window server
# (Tests/boot/smoke-windowserver.sh, ADR-655), one that types (Tests/boot/smoke-input.sh,
# ADR-624, and smoke-usb.sh, ADR-634), one that stores variables (Tests/boot/smoke-nvram.sh,
# ADR-770), one with the window server as launchd's job (Tests/boot/smoke-windowserver-display.sh),
# one that types into a window of it (Tests/boot/smoke-windowserver-input.sh, ADR-664) and one
# that runs a program under several signatures (Tests/boot/smoke-codesign.sh, ADR-790). Sets
# test_cdhashes, and adds to user_cdhash_args the --user-cdhash options for what an image trusts
# without making it part of the system.
build_test_roots() {
    local name report root hash _
    test_cdhashes=()
    for name in display iosurface windowserver windowserver-service windowserver-input input nvram codesign; do
        report=$("$FORGE" image -t "$arch-graphyx" "$name" 2>&1) || {
            printf '%s\n' "$report" >&2
            exit 1
        }
        report=$(tail -n 1 <<<"$report")
        printf '%s\n' "$report"
        root=${report##* Mach-O files, }
        root=${root%/root.img}
        [ -f "$root/root.img" ] || {
            echo "error: forge image wrote no $name image for $arch" >&2
            exit 1
        }
        while read -r hash _; do
            test_cdhashes+=("$hash")
        done <"$root/cdhashes"
        while read -r hash _; do
            user_cdhash_args+=(--user-cdhash "$hash")
        done <"$root/user-cdhashes"
        cp "$root/root.img" "$boot_out/$name.img"
    done
}

# The root of Tests/boot/smoke-programs.sh (ADR-1091): open-source programs that Homebrew
# built, from the directory REAL_PROGRAMS names, which Tests/programs/install.py wrote. They
# are not ours to store, so without the variable there is no such root. No program is run
# here. The signatures they came with stay; an unsigned one gets an ad hoc one. Sets
# programs_cdhashes.
build_programs() {
    local report image out state file hash from=${REAL_PROGRAMS:-}/$arch _
    programs_cdhashes=()
    [ -n "${REAL_PROGRAMS:-}" ] || return 0
    [ -f "$from/files" ] || {
        echo "error: no $from/files: REAL_PROGRAMS is a directory of Tests/programs/install.py" >&2
        exit 1
    }
    report=$("$FORGE" image -t "$arch-graphyx" programs 2>&1) || {
        printf '%s\n' "$report" >&2
        exit 1
    }
    report=$(tail -n 1 <<<"$report")
    printf '%s\n' "$report"
    image=${report##* Mach-O files, }
    image=${image%/root.img}
    while read -r hash _; do
        programs_cdhashes+=("$hash")
    done <"$image/cdhashes"
    out=$tc_run/programs
    mkdir "$out"
    cp -a "$image/root" "$out/root"
    cp -a "$from/root/." "$out/root/"
    while read -r state file; do
        file=$out/root/$file
        [ "$state" = signed ] || "$FORGE" codesign --identifier "$(basename "$file")" "$file"
        programs_cdhashes+=("$("$FORGE" codesign --cdhash "$file")")
    done <"$from/files"
    "$image/mkapfs" -z -n Programs "$out/root" "$boot_out/programs.img"
    find "$out/root/cases" -name '*.run' | wc -l >"$boot_out/programs.cases"
}

# tcsign refuses a list that names one cdhash twice, and the userland, launchd
# and test images share dyld and the system libraries, so each hash both carry
# is listed once. Sets cdhash_args to the --cdhash options for the hashes given.
trustcache_args() {
    local hash
    local -A seen=()
    cdhash_args=()
    for hash in "$@"; do
        [ -n "$hash" ] || continue
        [ -n "${seen[$hash]:-}" ] && continue
        seen[$hash]=1
        cdhash_args+=(--cdhash "$hash")
    done
}

# Apple's tests of the Objective-C runtime (ADR-271), for Tests/boot/smoke-objc.sh:
# Tools/objctest compiles them against the SDK, forge puts them on a volume. The two
# volumes have their system libraries in common, and a trust cache has a hash once.
build_objc_suite() {
    local report suite hash _
    declare -A seen=()
    "$FORGE" sdk -t "$arch-graphyx"
    Tools/objctest/build.sh --out "$tc_run/objctest"
    "$tc_run/objctest" --arch "$arch" --tests Libraries/objc4/test \
        --sdk "$build_root/$arch-graphyx/sysroot" \
        --known Tests/conformance/objc4/known-failures.txt \
        --include Tests/conformance/objc4/include \
        --out "$tc_run/objc-suite" --jobs "$(nproc)"
    report=$("$FORGE" image -t "$arch-graphyx" --add "$tc_run/objc-suite/root" objc-suite 2>&1) || {
        printf '%s\n' "$report" >&2
        exit 1
    }
    report=$(tail -n 1 <<<"$report")
    printf '%s\n' "$report"
    suite=${report##* Mach-O files, }
    suite=${suite%/root.img}
    for hash in "${userland_cdhashes[@]}"; do
        seen[$hash]=1
    done
    while read -r hash _; do
        [ -z "${seen[$hash]:-}" ] || continue
        userland_cdhashes+=("$hash")
    done <"$suite/cdhashes"
    # The tests themselves are not system code: the suite starts them with dyld
    # variables, which a program of the system does not take (ADR-794).
    while read -r hash _; do
        user_cdhash_args+=(--user-cdhash "$hash")
    done <"$suite/user-cdhashes"
    cp "$suite/root.img" "$boot_out/objc-suite.img"
}

if part kernel-x86_64 kernel-arm64; then
step "xnu compiles through its own Makefiles no worse than its floor (ADR-69)"
build_kc
# It writes the headers of the DriverKit classes the families have (ADR-201).
iig=$(mktemp -d "$out_base/iig.XXXXXX")/iig
bash Tools/iig/build.sh --out "$iig" >/dev/null
while read -r arch floor; do
    case $arch in "" | "#"*) continue ;; esac
    part "kernel-$arch" || continue
    # The kernel's images hold what the whole-tree build links. A run of every
    # part has built the tree above; a kernel part builds its own target here,
    # under the same assertion, and the tree part is where that step is judged.
    [ "$part_name" = all ] || tree_build "$arch"
    xnu_run=$(mktemp -d "$out_base/xnu.XXXXXX")
    out=$(FORGE="$FORGE" Kernel/make.sh "$arch" "$xnu_run")
    printf '%s\n' "$out"
    result=$(tail -n 1 <<<"$out")
    read -r _ _ _ units _ <<<"$result"
    [ "$units" -ge "$floor" ] || {
        echo "error: xnu $arch compiled $units units, below the floor $floor in Tools/ci/xnu-compile-floor.txt" >&2
        exit 1
    }
    [ "$units" -eq "$floor" ] || echo "notice: xnu $arch is above its floor $floor; raise it in Tools/ci/xnu-compile-floor.txt"
    IFS=, read -r _ failed_units exit_part _ <<<"$result"
    case $failed_units in
    " 0 failed") ;;
    *)
        echo "error: xnu $arch compiled with failures: $result" >&2
        exit 1
        ;;
    esac
    # Both kernels must link: x86_64, and arm64 as the VIRTBOARD board with our
    # board library (Manifests/xnu/KernelSupport/VIRTBOARD) in place of Apple's
    # closed one.
    case $exit_part in
    *" exit 0") ;;
    *)
        echo "error: xnu $arch build exited non-zero: $result" >&2
        exit 1
        ;;
    esac
    if [ "$arch" = arm64 ]; then
        # Wave 2 lane A: the arm64 image is a plain arm64 (ADR-11) static
        # kernel with nothing undefined and the version banner in it; the boot
        # job packs the same file into the arm64 kernel collection.
        facts="$xnu_run/$arch-graphyx/link-facts.txt"
        [ -f "$facts" ] || {
            echo "error: xnu $arch wrote no link facts at $facts" >&2
            exit 1
        }
        while IFS= read -r pattern; do
            grep -Eq -- "$pattern" "$facts" || {
                echo "error: xnu $arch link facts ($facts) lack /$pattern/" >&2
                exit 1
            }
        done <<'FACTS'
^headers-pass ok$
^kernel .+$
^size [0-9]+$
^filetype MH_MAGIC_64[[:space:]]+ARM64[[:space:]]+ALL[[:space:]]+0x00[[:space:]]+EXECUTE([[:space:]]|$)
^segment __TEXT 0xfffffe0007004000$
^undefined 0$
^version Darwin Kernel Version 25\.5\.0$
FACTS
        unstripped=""
        while read -r key value; do
            if [ "$key" = kernel ]; then unstripped=$value; fi
        done <"$facts"
        image=$(dirname "$unstripped")/$(basename "$unstripped" .unstripped)
        [ -f "$image" ] || image=$unstripped
        # design-arm64-board.md D-7: VIRTBOARD enforces BTI, so every global
        # function must start with a landing pad. Every arm64 kext the boot
        # collection carries goes through the same check when it is built.
        Tools/ci/check-bti.sh --exempt Tools/ci/bti-exempt.txt "$unstripped"
        boot_out=$out_base/xnu-boot-arm64
        mkdir -p "$boot_out"
        cp "$image" "$boot_out/kernel"
        cp "$facts" "$boot_out/link-facts.txt"
        # The arm64 boot collection (ADR-172): the kernel regrouped with
        # VirtBoardPlatform.kext (platform expert, GICv3, PSCI, PL031),
        # Image4.kext and Pthread.kext, as on x86_64; the boot job
        # boots it to T0 with Tests/boot/smoke-xnu-arm64.sh.
        hdrs_run=$(mktemp -d "$out_base/xnu-hdrs.XXXXXX")
        FORGE="$FORGE" Kernel/make.sh "$arch" "$hdrs_run" installhdrs
        kframework="$hdrs_run/$arch-graphyx/xnu/dst/System/Library/Frameworks/Kernel.framework"
        xnu_src="$xnu_run/$arch-graphyx/xnu/src"
        # The static trust cache on arm64 (ADR-173), as on x86_64 (ADR-165):
        # T0 built here (Tests/boot/t0/run.sh builds both arches, so this
        # block does not lean on the x86_64 pass), a copy ad-hoc signed with
        # 16 KiB pages, its cdhash in a TCHE image signed with a key made for
        # this build, Image4 compiled with that key's public half, and a
        # copy of the cache with one entry byte flipped that tcsign must refuse.
        # The boot job boots both with Tests/boot/smoke-xnu-arm64.sh.
        T0_BUILD_DIR=$boot_out/t0 bash Tests/boot/t0/run.sh
        [ -f "$boot_out/t0/t0-arm64" ] || {
            echo "error: Tests/boot/t0/run.sh wrote no $boot_out/t0/t0-arm64" >&2
            exit 1
        }
        tc_run=$(mktemp -d "$out_base/trustcache-arm64.XXXXXX")
        Tools/tcsign/build.sh --out "$tc_run/tcsign"
        cp "$boot_out/t0/t0-arm64" "$tc_run/launchd"
        "$FORGE" codesign --identifier org.graphyx.t0 "$tc_run/launchd"
        cdhash=$("$FORGE" codesign --cdhash "$tc_run/launchd")
        mkdir "$tc_run/key"
        sign_apfsroot
        sign_disk
        build_userland
        build_test_roots
        build_programs
        build_objc_suite
        trustcache_args "$cdhash" "$apfsroot_cdhash" "$apfswrite_cdhash" "$disk_cdhash" \
            "${userland_cdhashes[@]}" "${launchd_cdhashes[@]}" "${test_cdhashes[@]}" \
            "${programs_cdhashes[@]}"
        "$tc_run/tcsign" build --out "$tc_run/trustcache.img" \
            --key-header "$tc_run/key/tc_build_key.h" "${cdhash_args[@]}" "${user_cdhash_args[@]}"
        cp "$tc_run/trustcache.img" "$boot_out/launchd-trustcache.img"
        "$tc_run/tcsign" verify "$tc_run/trustcache.img" --key-header "$tc_run/key/tc_build_key.h"
        cp "$tc_run/trustcache.img" "$tc_run/trustcache-tampered.img"
        printf '\001' | dd of="$tc_run/trustcache-tampered.img" bs=1 seek=84 conv=notrunc status=none
        if "$tc_run/tcsign" verify "$tc_run/trustcache-tampered.img" \
            --key-header "$tc_run/key/tc_build_key.h"; then
            echo "error: tcsign accepted an arm64 trust cache with a flipped entry byte" >&2
            exit 1
        fi
        printf '%s\n' "$cdhash" >"$tc_run/launchd.cdhash"
        for f in launchd launchd.cdhash trustcache.img trustcache-tampered.img; do
            cp "$tc_run/$f" "$boot_out/$f"
        done
        platform_out=$boot_out/VirtBoardPlatform.kext
        image4_out=$boot_out/Image4.kext
        FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
            --kernel-framework "$kframework" \
            --xnu-src "$xnu_src" \
            --src Kernel/Extensions/Image4/src \
            --plist Kernel/Extensions/Image4/Info.plist \
            --include "$tc_run/key" --define TC_HAVE_BUILD_KEY=1 \
            --private-first --cflag -Wframe-larger-than=2048 \
            --out "$image4_out"
        build_pthread
        build_apfs
        build_tmpfs
        build_disk
        family_kext VirtBoardPlatform
        for kext in "$platform_out" "$image4_out" "$pthread_out" "$apfs_out" "$tmpfs_out" \
            "${disk_kexts[@]}"; do
            # A bundle of personalities alone has no code to check (ADR-624);
            # any other bundle without its executable stops the run here.
            binary=$(Tools/ci/kext-binary.sh "$kext")
            [ -n "$binary" ] || continue
            Tools/ci/check-bti.sh --exempt Tools/ci/bti-exempt.txt "$binary"
        done
        pseudo=$(find "$xnu_run/$arch-graphyx/xnu/obj" -type d -path '*/config/System.kext/PlugIns' | head -n 1)
        [ -d "$pseudo" ] || {
            echo "error: xnu $arch wrote no pseudo kexts under $xnu_run/$arch-graphyx/xnu/obj" >&2
            exit 1
        }
        "$KC" -o "$boot_out/boot.kc" --arch arm64 --kernel "$boot_out/kernel" \
            --pseudo "$pseudo" "$platform_out" "$image4_out" "$pthread_out" "$apfs_out" "$tmpfs_out" \
            "${disk_kexts[@]}"
        # The same with a kext that stops a driver, for smoke-usb.sh alone.
        "$KC" -o "$boot_out/usb.kc" --arch arm64 --kernel "$boot_out/kernel" \
            --pseudo "$pseudo" "$platform_out" "$image4_out" "$pthread_out" "$apfs_out" "$tmpfs_out" \
            "${disk_kexts[@]}" "$boot_out/USBStop.kext"
        Tools/ci/check-test-kexts.sh "$boot_out/boot.kc"
    fi
    if [ "$arch" = x86_64 ]; then
        # Wave 2 lane A: the linked x86_64 image must be what the loader and
        # Boot/run-xnu.sh place on the machine, with nothing undefined and the
        # xnu version banner string in it. The boot job boots the same file, so
        # it is kept with link-facts.txt for the artifact upload.
        facts="$xnu_run/$arch-graphyx/link-facts.txt"
        [ -f "$facts" ] || {
            echo "error: xnu $arch wrote no link facts at $facts" >&2
            exit 1
        }
        while IFS= read -r pattern; do
            grep -Eq -- "$pattern" "$facts" || {
                echo "error: xnu $arch link facts ($facts) lack /$pattern/" >&2
                exit 1
            }
        done <<'FACTS'
^headers-pass ok$
^kernel .+$
^size [0-9]+$
^filetype MH_MAGIC_64[[:space:]]+X86_64[[:space:]]+ALL[[:space:]]+0x00[[:space:]]+EXECUTE([[:space:]]|$)
^unixthread 1$
^segment __HIB 0xffffff8000100000$
^segment __TEXT 0xffffff8000200000$
^undefined 0$
^version Darwin Kernel Version 25\.5\.0$
FACTS
        unstripped=""
        while read -r key value; do
            if [ "$key" = kernel ]; then unstripped=$value; fi
        done <"$facts"
        image=$(dirname "$unstripped")/kernel
        [ -f "$image" ] || image=$unstripped
        boot_out=$out_base/xnu-boot
        mkdir -p "$boot_out"
        cp "$image" "$boot_out/kernel"
        cp "$facts" "$boot_out/link-facts.txt"
        # Wave 2 lane C: a kernel collection carrying ACPIPlatform.kext and the
        # pseudo kexts, packed with the kernelcache built above. The boot job
        # boots the same collection with Tests/boot/smoke-acpiplatform.sh.
        # Wave 2 lane D: Image4.kext rides in the same collection and
        # registers the Image4 and AMFI interfaces before the trust cache
        # runtime starts; Pthread.kext registers the pthread function
        # table before bsd_init calls pthread_init() (ADR-128).
        hdrs_run=$(mktemp -d "$out_base/xnu-hdrs.XXXXXX")
        FORGE="$FORGE" Kernel/make.sh "$arch" "$hdrs_run" installhdrs
        kframework="$hdrs_run/$arch-graphyx/xnu/dst/System/Library/Frameworks/Kernel.framework"
        xnu_src="$xnu_run/$arch-graphyx/xnu/src"
        # Wave 2 lane B (ADR-165): T0 as the ramdisk root (/sbin/launchd,
        # mockfs, md0), built first because the static trust cache names it.
        # The xnu build above left ld64 in build/toolchain, which T0 links
        # with. A copy is ad-hoc signed (4 KiB pages for x86_64) and its cdhash
        # goes into a TCHE image that Tools/tcsign signs with a key generated
        # for this build; Image4 below is compiled with that key's public
        # half, and the private half is never written. A second copy signed
        # under another identifier has a cdhash in no cache, and a copy of the
        # cache with one entry byte flipped must be refused; the boot job boots
        # all three with Tests/boot/smoke-xnu.sh and smoke-xnu-trustcache.sh.
        # machipc, the program Tests/boot/smoke-machipc.sh boots as launchd, is
        # signed the same way and is the cache's second entry.
        T0_BUILD_DIR=$boot_out/t0 bash Tests/boot/t0/run.sh
        tc_run=$(mktemp -d "$out_base/trustcache.XXXXXX")
        Tools/tcsign/build.sh --out "$tc_run/tcsign"
        cp "$boot_out/t0/t0-x86_64" "$tc_run/launchd"
        "$FORGE" codesign --identifier org.graphyx.t0 "$tc_run/launchd"
        cdhash=$("$FORGE" codesign --cdhash "$tc_run/launchd")
        bash Tests/boot/machipc/build.sh "$tc_run/machipc"
        "$FORGE" codesign --identifier org.graphyx.machipc "$tc_run/machipc"
        machipc_cdhash=$("$FORGE" codesign --cdhash "$tc_run/machipc")
        cp "$boot_out/t0/t0-x86_64" "$tc_run/launchd-unknown"
        "$FORGE" codesign --identifier org.graphyx.t0.unknown "$tc_run/launchd-unknown"
        unknown_cdhash=$("$FORGE" codesign --cdhash "$tc_run/launchd-unknown")
        mkdir "$tc_run/key"
        sign_apfsroot
        sign_disk
        build_userland
        build_test_roots
        build_programs
        build_objc_suite
        trustcache_args "$cdhash" "$machipc_cdhash" "$apfsroot_cdhash" "$apfswrite_cdhash" "$disk_cdhash" \
            "${userland_cdhashes[@]}" "${launchd_cdhashes[@]}" "${test_cdhashes[@]}" \
            "${programs_cdhashes[@]}"
        "$tc_run/tcsign" build --out "$tc_run/trustcache.img" \
            --key-header "$tc_run/key/tc_build_key.h" "${cdhash_args[@]}" "${user_cdhash_args[@]}"
        cp "$tc_run/trustcache.img" "$boot_out/launchd-trustcache.img"
        "$tc_run/tcsign" verify "$tc_run/trustcache.img" --key-header "$tc_run/key/tc_build_key.h"
        cp "$tc_run/trustcache.img" "$tc_run/trustcache-tampered.img"
        # Byte 84 is the first entry's hash type, 2 (SHA-256); 1 (SHA-1) is a
        # well-formed entry, so only the signature can catch the change.
        printf '\001' | dd of="$tc_run/trustcache-tampered.img" bs=1 seek=84 conv=notrunc status=none
        if "$tc_run/tcsign" verify "$tc_run/trustcache-tampered.img" \
            --key-header "$tc_run/key/tc_build_key.h"; then
            echo "error: tcsign accepted a trust cache with a flipped entry byte" >&2
            exit 1
        fi
        printf '%s\n' "$cdhash" >"$tc_run/launchd.cdhash"
        printf '%s\n' "$unknown_cdhash" >"$tc_run/launchd-unknown.cdhash"
        for f in launchd launchd.cdhash launchd-unknown launchd-unknown.cdhash machipc \
            trustcache.img trustcache-tampered.img; do
            cp "$tc_run/$f" "$boot_out/$f"
        done
        kext_out=$boot_out/ACPIPlatform.kext
        image4_out=$boot_out/Image4.kext
        FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
            --kernel-framework "$kframework" \
            --xnu-src "$xnu_src" \
            --src Kernel/Extensions/Image4/src \
            --plist Kernel/Extensions/Image4/Info.plist \
            --include "$tc_run/key" --define TC_HAVE_BUILD_KEY=1 \
            --private-first --cflag -Wframe-larger-than=2048 \
            --out "$image4_out"
        build_pthread
        build_apfs
        build_tmpfs
        build_disk
        family_kext ACPIPlatform
        pseudo=$(find "$xnu_run/$arch-graphyx/xnu/obj" -type d -path '*/config/System.kext/PlugIns' | head -n 1)
        [ -d "$pseudo" ] || {
            echo "error: xnu $arch wrote no pseudo kexts under $xnu_run/$arch-graphyx/xnu/obj" >&2
            exit 1
        }
        "$KC" -o "$boot_out/boot.kc" --kernel "$boot_out/kernel" --pseudo "$pseudo" \
            "$kext_out" "$image4_out" "$pthread_out" "$apfs_out" "$tmpfs_out" "${disk_kexts[@]}"
        "$KC" -o "$boot_out/usb.kc" --kernel "$boot_out/kernel" --pseudo "$pseudo" \
            "$kext_out" "$image4_out" "$pthread_out" "$apfs_out" "$tmpfs_out" "${disk_kexts[@]}" \
            "$boot_out/USBStop.kext"
        Tools/ci/check-test-kexts.sh "$boot_out/boot.kc"
    fi
    step "iig: the DriverKit headers it generates compile for $arch (WP1.9)"
    FORGE="$FORGE" KERNEL_EXPORT_HDRS="$xnu_run/$arch-graphyx/xnu/obj/EXPORT_HDRS" Tests/iig/driverkit-headers.sh
done <Tools/ci/xnu-compile-floor.txt
fi # part

# After the x86_64 kernel, whose step builds the x86_64 SDK this one compiles against.
if part kernel-x86_64; then
step "iig: the headers it writes are the checked-in ones, byte for byte"
bash Tools/iig/build.sh --out "$build_root/host/bin/iig" >/dev/null
IIG="$build_root/host/bin/iig" FORGE="$FORGE" bash Tests/iig/golden.sh

step "iig: it refuses what it cannot generate from, with a reason and no output"
IIG="$build_root/host/bin/iig" FORGE="$FORGE" bash Tests/iig/refused.sh
fi # part

if part tree; then
step "the read-only S01 commands answer for the built tree"
# grep reads to the end (no -q), so forge never writes into a closed pipe.
"$FORGE" graph libhello | grep -x 'libhello (foundation) -> libSystem' >/dev/null
read -r deployment <Tools/forge/deployment-version
"$FORGE" shell -t arm64-graphyx --print libhello | grep -- "--target=arm64-graphyx-macosx$deployment " >/dev/null
"$FORGE" sdk -t x86_64-graphyx
[ -f "$build_root/x86_64-graphyx/sysroot/usr/lib/libhello.dylib" ]
"$FORGE" audit size -t x86_64-graphyx | grep 'total (x86_64-graphyx)' >/dev/null

# The negative fixtures ran above as `forge test forge-negative`.
step "license audit"
"$FORGE" audit license
fi # part

if [ "$part_name" = all ]; then
    printf '\nall gates passed\n'
else
    printf '\ngates passed: part %s\n' "$PART"
fi
