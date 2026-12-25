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
# usage: gates.sh <stage-1 LLVM directory> <commit-range>
#        (the range holds the commits whose messages are checked)

set -euo pipefail
step_name=start
trap 'code=$?; echo "error: gates.sh line $LINENO exited $code in step $step_name: $BASH_COMMAND" >&2' ERR

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <stage-1 LLVM directory> <commit-range>" >&2
    exit 2
fi
LLVM=$1
RANGE=$2
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

step() {
    step_name=$1
    printf '\n== %s\n' "$*"
}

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

step "lint the CI and boot scripts"
step "byacc's skeleton survives a three-argument realloc macro (S02)"
Tests/toolchain/byacc-realloc/run.sh

for f in Tools/ci/*.sh Tools/toolchain/*.sh Tools/toolchain/*/*.sh Tests/gates/*.sh Tests/tools/run.sh Tests/tools/*/*.sh Tests/forge/*/*.sh Tests/probes/run.sh Tests/boot/*.sh Tests/boot/t0/run.sh Tests/toolchain/*/*.sh Tests/iig/*.sh Tests/kexts/*/*.sh Manifests/mig/tests/*.sh Manifests/libfirehose_kernel/*.sh Tools/xnu-setup/*.sh Manifests/xnu-headers/*.sh Manifests/Libc-headers/*.sh Tests/userland/*/*.sh Boot/*.sh Kernel/make.sh Kernel/kext.sh; do
    bash -n "$f"
done
shellcheck Tools/ci/*.sh Tools/toolchain/*.sh Tools/toolchain/*/*.sh Tests/gates/*.sh Tests/tools/run.sh Tests/tools/*/*.sh Tests/forge/*/*.sh Tests/probes/run.sh Tests/boot/*.sh Tests/boot/t0/run.sh Tests/toolchain/*/*.sh Tests/iig/*.sh Tests/kexts/*/*.sh Manifests/mig/tests/*.sh Manifests/libfirehose_kernel/*.sh Tools/xnu-setup/*.sh Manifests/xnu-headers/*.sh Manifests/Libc-headers/*.sh Tests/userland/*/*.sh Boot/*.sh Kernel/make.sh Kernel/kext.sh

step "host-tool, SPDX, format, layout and commit-subject gates"
Tools/ci/check-host-tools.sh
Tools/ci/check-spdx.sh
Tools/ci/check-format.sh
Tools/ci/check-layout.sh
Tools/ci/check-crate-licenses.sh
Tools/ci/check-vendored-licenses.sh
Tools/ci/check-corecrypto-contract.sh
Tools/ci/check-commit-subjects.sh "$RANGE"

step "framework sources build for arm64, x86_64 and riscv64"
Tools/ci/check-arch.sh

step "string substrate: a compiled literal is read by CFString"
Tests/apps/cf-string/run-host.sh

step "host-tool tests"
Tests/tools/run.sh

step "bench-compare: a slowdown must repeat to fail"
bash Tests/gates/bench-compare-test.sh

step "bench-floor: a ratio under its stored floor twice must fail"
bash Tests/gates/bench-floor-test.sh

step "boot loader: malformed ELF is refused"
Tests/boot/elf-parse.sh

step "boot loader: malformed Mach-O is refused"
Tests/boot/macho-parse.sh

step "boot loader: the command line is the firmware's, not a built-in one"
Tests/boot/cmdline.sh

step "boot loader: only a well-formed ACPI MCFG names the PCI window"
Tests/boot/acpi-mcfg.sh

step "boot loader: boot_args.Video is the firmware's GOP mode (S04)"
Tests/boot/video.sh

step "boot loader: ExitBootServices retries without boot services"
Tests/boot/exit-boot.sh

step "boot loader: placement, arena, runtime regions, frequencies and seed (S04)"
Tests/boot/handoff-units.sh

# AGENTS.md: a run builds into a new directory and reuses none, so cargo
# writes into one of its own under BUILD_DIR (or build/). forge has no such
# option: S01 has it write build/<target>/build.ninja in the tree it builds,
# so the forge builds below update build/<arch>-graphyx as ninja does, and the
# checks read build.ninja there.
out_base=${BUILD_DIR:-$ROOT/build}/gates
mkdir -p "$out_base"
cargo_out=$(mktemp -d "$out_base/run.XXXXXX")

step "forge: tests, lints"
cargo test --locked --manifest-path Tools/forge/Cargo.toml --target-dir "$cargo_out/forge"
cargo clippy --locked --manifest-path Tools/forge/Cargo.toml --target-dir "$cargo_out/forge" --all-targets -- -D warnings

step "kernelcache: tests, lints (ADR-84)"
cargo test --locked --manifest-path Tools/kernelcache/Cargo.toml --target-dir "$cargo_out/kernelcache"
cargo clippy --locked --manifest-path Tools/kernelcache/Cargo.toml --target-dir "$cargo_out/kernelcache" --all-targets -- -D warnings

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
mapfile -t tests <<<"$names"
[ -n "$names" ] || {
    echo "error: no test.toml under Tests/ names a test to run" >&2
    exit 1
}
# clang takes its target from the name it is run by, so these links are the
# cross compilers of the libcc_kext arm64 and riscv64 suites; there is no GCC.
mkdir "$cargo_out/cross"
for triple in aarch64-linux-gnu riscv64-linux-gnu; do
    ln -s "$llvm_bin/clang" "$cargo_out/cross/$triple-clang"
done
PATH="$PATH:$cargo_out/cross" CC_AARCH64=aarch64-linux-gnu-clang CC_RISCV64=riscv64-linux-gnu-clang \
    "$FORGE" test "${tests[@]}"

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

step "libcorecrypto links freestanding for arm64 and x86_64"
# libcorecrypto is the only component built with CCGLUE_FREESTANDING and no
# libSystem behind it, so an undefined symbol there is a link failure CI cannot
# see until the whole-tree build reaches it.
Tools/ci/check-libcorecrypto-link.sh

step "forge build of the whole tree, which runs the S02 Mach-O assertion after every link"
# hello and hello-cli are Mach-O files that make Linux system calls, not
# Darwin programs (GAP-07); the assertion checks their format only. xnu is
# built by Kernel/make.sh, not forge (ADR-69), so the whole-tree build has no
# error. Each link output must pass the assertion, which forge prints as a
# "mach-o ok" line. The outputs expected are the link edges forge wrote into
# build.ninja, so a new component needs no change here.
for arch in x86_64 arm64; do
    code=0
    out=$("$FORGE" build -t "$arch-graphyx" 2>&1) || code=$?
    printf '%s\n' "$out"
    errors=$(grep '^error' <<<"$out" || true)
    linked=$(while read -r word path rule _; do
        if [ "$word" = build ] && [[ $rule == link_* ]]; then
            printf '%s\n' "${path%:}"
        fi
    done <"build/$arch-graphyx/build.ninja" | sort)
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
done

step "forge codesign embeds an ad-hoc signature and --verify recomputes its pages"
# Sign a copy of what the whole-tree build just linked: a real link output, with
# the build's own copies left as linked. A flipped byte then has to make
# --verify fail, or its page check is a rubber stamp.
macho=$(while read -r word path rule _; do
    if [ "$word" = build ] && [[ $rule == link_* ]]; then
        printf '%s\n' "build/x86_64-graphyx/${path%:}"
        break
    fi
done <"build/x86_64-graphyx/build.ninja")
[ -n "$macho" ] || {
    echo "error: no link output under build/x86_64-graphyx to sign" >&2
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

step "kernelcache refuses input it cannot put in a collection"
# The boot smoke builds and boots a real collection; here only the refusals are
# cheap enough for the gates: an ELF, and a missing output.
kc_out=$(mktemp -d "$out_base/kernelcache.XXXXXX")
cargo build --locked --manifest-path Tools/kernelcache/Cargo.toml --target-dir "$kc_out/cargo"
KC=$kc_out/cargo/debug/kernelcache
if "$KC" -o "$kc_out/out" "$KC" 2>/dev/null; then
    echo "error: kernelcache accepted an ELF member" >&2
    exit 1
fi
if "$KC" "$KC" 2>/dev/null; then
    echo "error: kernelcache wrote no-named output" >&2
    exit 1
fi

step "xnu compiles through its own Makefiles no worse than its floor (ADR-69)"
while read -r arch floor; do
    case $arch in "" | "#"*) continue ;; esac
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
    # Only x86_64 links today. arm64 compiles with no failures but cannot link
    # until our board library replaces the closed one (lane E); its link is
    # required here once that lands.
    case $exit_part in
    *" exit 0") ;;
    *)
        if [ "$arch" = x86_64 ]; then
            echo "error: xnu $arch build exited non-zero: $result" >&2
            exit 1
        fi
        echo "notice: xnu $arch does not link yet (board library, lane E): $result"
        ;;
    esac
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
^version Darwin Kernel Version 12377\.121\.6$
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
        kext_out=$boot_out/ACPIPlatform.kext
        image4_out=$boot_out/Image4.kext
        pthread_out=$boot_out/Pthread.kext
        FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
            --kernel-framework "$kframework" \
            --xnu-src "$xnu_src" \
            --src Kernel/Extensions/ACPIPlatform/src \
            --plist Kernel/Extensions/ACPIPlatform/Info.plist \
            --out "$kext_out"
        FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
            --kernel-framework "$kframework" \
            --xnu-src "$xnu_src" \
            --src Kernel/Extensions/Image4/src \
            --plist Kernel/Extensions/Image4/Info.plist \
            --out "$image4_out"
        FORGE="$FORGE" bash Kernel/kext.sh --arch "$arch" \
            --kernel-framework "$kframework" \
            --xnu-src "$xnu_src" \
            --src Libraries/libpthread/kern \
            --plist Kernel/Extensions/Pthread/Info.plist \
            --module pthread \
            --include Libraries/libpthread --include Libraries/libpthread/include \
            --include Libraries/libpthread/private --private-first \
            --define __PTHREAD_EXPOSE_INTERNALS__=1 --cflag -Wno-int-conversion \
            --out "$pthread_out"
        pseudo=$(find "$xnu_run/$arch-graphyx/xnu/obj" -type d -path '*/config/System.kext/PlugIns' | head -n 1)
        [ -d "$pseudo" ] || {
            echo "error: xnu $arch wrote no pseudo kexts under $xnu_run/$arch-graphyx/xnu/obj" >&2
            exit 1
        }
        "$KC" -o "$boot_out/boot.kc" --kernel "$boot_out/kernel" --pseudo "$pseudo" \
            "$kext_out" "$image4_out" "$pthread_out"
        # Wave 2 lane D: T0 as the ramdisk root (/sbin/launchd, mockfs, md0).
        # The xnu build above left ld64 in build/toolchain, which T0 links
        # with; the boot job boots the x86_64 image with Tests/boot/smoke-xnu.sh.
        T0_BUILD_DIR=$boot_out/t0 bash Tests/boot/t0/run.sh
        if [ "$arch" = x86_64 ]; then
            bash Tests/boot/machipc/build.sh "$boot_out/t0/machipc"
        fi
    fi
    step "iig: the DriverKit headers it generates compile for $arch (WP1.9)"
    FORGE="$FORGE" KERNEL_EXPORT_HDRS="$xnu_run/$arch-graphyx/xnu/obj/EXPORT_HDRS" Tests/iig/driverkit-headers.sh
done <Tools/ci/xnu-compile-floor.txt

step "the read-only S01 commands answer for the built tree"
# grep reads to the end (no -q), so forge never writes into a closed pipe.
"$FORGE" graph libhello | grep -x 'libhello (foundation)' >/dev/null
read -r deployment <Tools/forge/deployment-version
"$FORGE" shell -t arm64-graphyx --print libhello | grep -- "--target=arm64-graphyx-macosx$deployment " >/dev/null
"$FORGE" sdk -t x86_64-graphyx
[ -f build/x86_64-graphyx/sysroot/usr/lib/libhello.dylib ]
"$FORGE" audit size -t x86_64-graphyx | grep 'total (x86_64-graphyx)' >/dev/null

# The negative fixtures ran above as `forge test forge-negative`.
step "license audit"
"$FORGE" audit license

printf '\nall gates passed\n'
