#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds each probe, Tests/probes/<group>/<probe>/main.c, main.m or main.swift,
# with the macOS SDK's clang or Apple's swiftc, runs it, and writes its output
# and the facts of the machine into one results file to send back
# (SYSTEM-DESIGN.md 2.3, Tests/probes/REQUESTS.md). A main.m probe is Objective-C built with ARC and
# linked against the macOS SDK's Foundation framework; a main.swift probe is
# built for macOS 26.0.
# It runs on macOS on Apple hardware only, as an ordinary user, with the stock
# /bin/bash 3.2, so it avoids newer bash features.
#
# With --compile-only it builds every probe for arm64 and x86_64 with the same
# compiler lines, runs none and writes no results file: CI does this on its Mac
# runner, so a probe written on Linux is compiled before it reaches a person's
# Mac. A probe that uses an API newer than some SDK says so in a line of its
# source, `probe-sdk: 26.4` (in a comment, within the first 40 lines). Only
# --compile-only reads it: there a probe whose SDK is newer than the machine's is
# listed as skipped, neither built nor failed. A probe without the line must
# build. The run for results ignores the line and builds every probe.
#
# usage: run.sh [--out DIR] [--workdir DIR] [--arch ARCH]... [GROUP/PROBE]...
#        run.sh --compile-only [--out DIR] [--arch ARCH]... [GROUP/PROBE]...
#   --out DIR      new directory for binaries and results
#                  (default .scratch/probes/<UTC time> in the checkout)
#   --workdir DIR  existing directory on the volume the probes should use, for
#                  example a mounted HFS+ image; a new subdirectory is made there
#   --arch ARCH    arm64 or x86_64, repeatable (default: the native one, plus
#                  x86_64 under Rosetta on Apple silicon when it is installed)
#   GROUP/PROBE    run only these probes, for example syscall/open-close
set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)

die() {
    echo "run.sh: $*" >&2
    exit 2
}

out=""
workdir=""
arches=()
probes=()
compile_only=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --out) [ "$#" -ge 2 ] || die "--out needs a directory"; out=$2; shift 2 ;;
        --workdir) [ "$#" -ge 2 ] || die "--workdir needs a directory"; workdir=$2; shift 2 ;;
        --arch) [ "$#" -ge 2 ] || die "--arch needs arm64 or x86_64"; arches+=("$2"); shift 2 ;;
        --compile-only) compile_only=1; shift ;;
        -h | --help)
            echo "usage: $0 [--out DIR] [--workdir DIR] [--arch ARCH]... [GROUP/PROBE]..."
            echo "       $0 --compile-only [--out DIR] [--arch ARCH]... [GROUP/PROBE]..."
            exit 0
            ;;
        -*) die "unknown option $1" ;;
        *) probes+=("$1"); shift ;;
    esac
done
# Probes are compiled from inside the checkout, so a relative path given here
# must not be read against that directory.
case "$out" in "" | /*) ;; *) out="$PWD/$out" ;; esac
case "$workdir" in "" | /*) ;; *) workdir="$PWD/$workdir" ;; esac

[ "$(uname -s)" = Darwin ] || die "probes observe macOS; run this on a Mac"
# The reboot probe asks for a halt and expects EPERM; as root the Mac would halt.
[ "$(id -u)" -ne 0 ] || die "run as an ordinary user, not root"
command -v xcrun >/dev/null 2>&1 ||
    die "xcrun not found; install the Command Line Tools: xcode-select --install"
xcrun --find clang >/dev/null 2>&1 ||
    die "xcrun finds no clang; install the Command Line Tools: xcode-select --install"

# sysctl_or <name> <fallback>: the value, or the fallback when the key is absent.
sysctl_or() {
    sysctl -n "$1" 2>/dev/null || echo "$2"
}

# The hardware decides which runs are translated, not `uname -m`: a bash running
# under Rosetta reports x86_64 on Apple silicon.
if [ "$(sysctl_or hw.optional.arm64 0)" = 1 ]; then
    hardware=arm64
else
    hardware=x86_64
fi
runner_translated=$(sysctl_or sysctl.proc_translated 0)
# Compiling for the other architecture needs no Rosetta, so both are built.
if [ "$compile_only" -eq 1 ] && [ "${#arches[@]}" -eq 0 ]; then
    arches=(arm64 x86_64)
fi
if [ "${#arches[@]}" -eq 0 ]; then
    arches=("$hardware")
    if [ "$hardware" = arm64 ] && arch -x86_64 /usr/bin/true 2>/dev/null; then
        arches+=(x86_64)
    fi
fi
for a in "${arches[@]}"; do
    case "$compile_only/$hardware/$a" in
        1/*/arm64 | 1/*/x86_64) ;;
        0/arm64/arm64 | 0/arm64/x86_64 | 0/x86_64/x86_64) ;;
        *) die "cannot run $a probes on $hardware hardware" ;;
    esac
done

if [ "${#probes[@]}" -eq 0 ]; then
    for src in "$ROOT"/Tests/probes/*/*/main.c "$ROOT"/Tests/probes/*/*/main.m \
        "$ROOT"/Tests/probes/*/*/main.swift; do
        [ -f "$src" ] || continue
        dir=${src%/*}
        rel=${dir#"$ROOT"/Tests/probes/}
        seen=0
        for existing in ${probes[@]+"${probes[@]}"}; do
            if [ "$existing" = "$rel" ]; then
                seen=1
            fi
        done
        if [ "$seen" -eq 0 ]; then
            probes+=("$rel")
        fi
    done
fi
[ "${#probes[@]}" -gt 0 ] || die "no probes found under $ROOT/Tests/probes"
for p in "${probes[@]}"; do
    [ -f "$ROOT/Tests/probes/$p/main.c" ] || [ -f "$ROOT/Tests/probes/$p/main.m" ] ||
        [ -f "$ROOT/Tests/probes/$p/main.swift" ] ||
        die "no probe $p (expected Tests/probes/$p/main.c, main.m or main.swift)"
done

if [ "$compile_only" -eq 1 ] && [ -n "$workdir" ]; then
    die "--compile-only runs no probe, so it takes no --workdir"
fi
if [ -n "$workdir" ]; then
    [ -d "$workdir" ] || die "--workdir $workdir is not a directory"
fi
stamp=$(date -u +%Y%m%dT%H%M%SZ)
[ -n "$out" ] || out="$ROOT/.scratch/probes/$stamp"
[ ! -e "$out" ] || die "$out exists; every run writes a new directory"
mkdir -p "$out/bin" || die "cannot create $out"
if [ -n "$workdir" ]; then
    work="$workdir/bootprobe-$stamp"
    volume=workdir
else
    work="$out/work"
    volume=disk
fi
[ "$compile_only" -eq 1 ] || mkdir "$work" || die "cannot create $work"

model=$(sysctl_or hw.model unavailable)
macos_version=$(sw_vers -productVersion)
case "$macos_version" in
    26.5 | 26.5.*) target_match=yes ;;
    *) target_match=no ;;
esac
build=$(sw_vers -buildVersion)
# The time and the volume tell apart the runs of one machine, such as the run on
# the Mac's disk and the one with --workdir on an HFS+ image.
results="$out/$stamp-$model-$build-$volume.txt"

# scrub: copy stdin to stdout with the checkout, the output directory and the
# home directory replaced by placeholders. Compiler messages name absolute
# paths, which carry the user name, and the results file is committed.
scrub() {
    local line
    while IFS= read -r line || [ -n "$line" ]; do
        line=${line//"$ROOT"\//}
        line=${line//"$ROOT"/.}
        line=${line//"$out"/<out>}
        if [ -n "${HOME:-}" ]; then
            line=${line//"$HOME"/<home>}
        fi
        printf '%s\n' "$line"
    done
}

commit=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null) || commit=unknown
changed=$(git -C "$ROOT" status --porcelain -- Tests/probes 2>/dev/null) || changed=""
clang_version=$(xcrun clang --version 2>&1) || clang_version=unknown
read -r clang_first <<<"$clang_version"
swiftc_version=$(xcrun swiftc --version 2>/dev/null) || swiftc_version=unavailable
read -r swiftc_first <<<"$swiftc_version"
# swiftc has no -arch, so a Swift probe needs a whole target. The Mac's own compiler
# names it (ARCH-VENDOR-SYSTEM, without a version); only the architecture is replaced.
swift_platform=$(xcrun swiftc -print-target-info 2>/dev/null |
    plutil -extract target.unversionedTriple raw -o - - 2>/dev/null) || swift_platform=""
swift_platform=${swift_platform#*-}

# compile_line PROBE ARCH: sets src and compile to the source of the probe and the
# compiler line for it. Built from the checkout with a relative source path, so
# the compiler's messages name the file the way the tree does. A main.m probe is
# Objective-C linked against the SDK's Foundation; a main.c probe is C. The run
# for results and --compile-only both build with this line and no other.
compile_line() {
    src="Tests/probes/$1/main.c"
    compile=(clang -arch "$2" -std=gnu11 -O1 -Wall -Wextra -Werror)
    if [ -f "$ROOT/Tests/probes/$1/main.m" ]; then
        src="Tests/probes/$1/main.m"
        compile=(clang -arch "$2" -fobjc-arc -framework Foundation -O1 -Wall -Wextra -Werror)
    elif [ -f "$ROOT/Tests/probes/$1/main.swift" ]; then
        src="Tests/probes/$1/main.swift"
        compile=(swiftc -target "$2-${swift_platform}26.0" -swift-version 5 -O -warnings-as-errors)
    fi
}

# probe_sdk SOURCE: prints the SDK version the probe says it needs, or nothing.
probe_sdk() {
    local line n=0
    while IFS= read -r line && [ "$n" -lt 40 ]; do
        n=$((n + 1))
        case "$line" in
            *probe-sdk:*)
                read -r line _ <<<"${line#*probe-sdk:}"
                case "$line" in
                    "" | *[!0-9.]* | .* | *. | *..*) die "$1: probe-sdk names no version: '$line'" ;;
                esac
                echo "$line"
                return 0
                ;;
        esac
    done <"$1"
}

# version_newer A B: true when version A is newer than B, part by part as numbers.
version_newer() {
    local a=$1 b=$2 x y
    while [ -n "$a" ] || [ -n "$b" ]; do
        x=${a%%.*}
        y=${b%%.*}
        case "$a" in *.*) a=${a#*.} ;; *) a="" ;; esac
        case "$b" in *.*) b=${b#*.} ;; *) b="" ;; esac
        x=$((10#${x:-0}))
        y=$((10#${y:-0}))
        if [ "$x" -gt "$y" ]; then return 0; fi
        if [ "$x" -lt "$y" ]; then return 1; fi
    done
    return 1
}

# --compile-only: every probe is built for every architecture, as many at once as
# the machine has processors, and reported in the order of the list.
compile_all() {
    local sdk sdk_build xcode jobs a p name need running=0 line
    local compiled=0 skipped=0 failed_builds=0 skipped_list=""
    sdk=$(xcrun --show-sdk-version 2>/dev/null) || sdk=""
    case "$sdk" in
        "" | *[!0-9.]*) die "xcrun names no SDK version ('$sdk'); nothing can be judged" ;;
    esac
    sdk_build=$(xcrun --show-sdk-build-version 2>/dev/null) || sdk_build=unknown
    xcode=$(xcodebuild -version 2>/dev/null | tr '\n' ' ') || xcode=""
    echo "compile-only: macOS $macos_version ($build), ${xcode:-Xcode unavailable}"
    echo "compile-only: SDK $sdk ($sdk_build)"
    echo "compile-only: $clang_first"
    echo "compile-only: $swiftc_first"
    echo "compile-only: a probe that needs a newer SDK than $sdk is skipped, not failed"
    jobs=$(sysctl_or hw.ncpu 2)
    case "$jobs" in "" | *[!0-9]* | 0) jobs=2 ;; esac
    for a in "${arches[@]}"; do
        for p in "${probes[@]}"; do
            name="${p//\//-}-$a"
            compile_line "$p" "$a"
            need=$(probe_sdk "$ROOT/$src") || exit 2
            if [ -n "$need" ] && version_newer "$need" "$sdk"; then
                echo "skipped $need" >"$out/bin/$name.status"
                continue
            fi
            (
                if (cd "$ROOT" && xcrun "${compile[@]}" -o "$out/bin/$name" "$src") >"$out/bin/$name.log" 2>&1; then
                    echo "ok" >"$out/bin/$name.status"
                else
                    echo "failed" >"$out/bin/$name.status"
                fi
            ) &
            running=$((running + 1))
            if [ "$running" -ge "$jobs" ]; then
                wait
                running=0
            fi
        done
    done
    wait
    for a in "${arches[@]}"; do
        for p in "${probes[@]}"; do
            name="${p//\//-}-$a"
            line=""
            [ ! -f "$out/bin/$name.status" ] || read -r line <"$out/bin/$name.status"
            case "$line" in
                ok)
                    compiled=$((compiled + 1))
                    echo "ok      $p ($a)"
                    ;;
                skipped*)
                    skipped=$((skipped + 1))
                    echo "skipped $p ($a): needs SDK ${line#skipped }, this machine has $sdk"
                    skipped_list="$skipped_list- \`$p\` ($a): needs SDK ${line#skipped }
"
                    ;;
                *)
                    failed_builds=$((failed_builds + 1))
                    echo "FAILED  $p ($a)"
                    [ ! -f "$out/bin/$name.log" ] || scrub <"$out/bin/$name.log"
                    ;;
            esac
        done
    done
    echo "compile-only: $compiled compiled, $skipped skipped for the SDK, $failed_builds failed"
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        {
            echo "### Mac probes, compile only"
            echo
            echo "SDK $sdk ($sdk_build), macOS $macos_version, $clang_first"
            echo
            echo "$compiled compiled, $skipped skipped for the SDK, $failed_builds failed."
            if [ "$skipped" -ne 0 ]; then
                echo
                echo "Never compiled here, because the probe needs a newer SDK than this machine has:"
                echo
                printf '%s' "$skipped_list"
            fi
        } >>"$GITHUB_STEP_SUMMARY"
    fi
    if [ "$failed_builds" -ne 0 ]; then
        echo "run.sh: $failed_builds probe build(s) failed" >&2
        exit 1
    fi
    if [ "$compiled" -eq 0 ]; then
        echo "run.sh: no probe was compiled: SDK $sdk is older than every probe asks for" >&2
        exit 1
    fi
    exit 0
}
if [ "$compile_only" -eq 1 ]; then
    compile_all
fi

# Record facts only, never the host name, user name or serial number: the file
# is committed to a public repository. uname -a would print the host name, so
# the fields are named one by one.
{
    echo "# SPDX-License-Identifier: BSD-2-Clause"
    echo "# Copyright (c) 2026 The GRAPHYX Authors"
    echo "format: graphyx-probe-results 1"
    echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "commit: $commit"
    if [ -n "$changed" ]; then
        echo "probes-modified-locally: yes"
    fi
    echo "macos.product: $(sw_vers -productName)"
    echo "macos.version: $macos_version"
    echo "macos.target: 26.5"
    echo "macos.target-match: $target_match"
    echo "macos.build: $build"
    echo "uname: $(uname -s -r -v -m)"
    echo "hw.model: $model"
    echo "hardware.arch: $hardware"
    echo "runner.translated: $runner_translated"
    echo "cpu: $(sysctl_or machdep.cpu.brand_string unavailable)"
    echo "hw.ncpu: $(sysctl_or hw.ncpu unavailable)"
    echo "hw.memsize: $(sysctl_or hw.memsize unavailable)"
    echo "hw.pagesize: $(sysctl_or hw.pagesize unavailable)"
    echo "sdk.version: $(xcrun --show-sdk-version 2>/dev/null || echo unknown)"
    echo "sdk.build: $(xcrun --show-sdk-build-version 2>/dev/null || echo unknown)"
    echo "clang: $clang_first"
    echo "swiftc: $swiftc_first"
    if [ -n "$workdir" ]; then
        echo "workdir: given with --workdir"
    fi
} >"$results"

failed=0
for a in "${arches[@]}"; do
    translated=0
    if [ "$a" != "$hardware" ]; then
        translated=1
    fi
    for p in "${probes[@]}"; do
        name="${p//\//-}-$a"
        bin="$out/bin/$name"
        echo "== probe $p arch=$a translated=$translated" >>"$results"
        compile_line "$p" "$a"
        if ! (cd "$ROOT" && xcrun "${compile[@]}" -o "$bin" "$src") >"$out/bin/$name.log" 2>&1; then
            echo "build-failed" >>"$results"
            scrub <"$out/bin/$name.log" >>"$results"
            echo "run.sh: $p ($a) did not build; see $results" >&2
            failed=$((failed + 1))
            continue
        fi
        mkdir "$work/$name" || die "cannot create $work/$name"
        status=0
        # On Apple silicon `arch` picks the slice explicitly, so an arm64 probe runs
        # natively even when this bash itself runs under Rosetta.
        if [ "$hardware" = arm64 ]; then
            arch "-$a" "$bin" "$work/$name" </dev/null >"$out/bin/$name.out" 2>&1 || status=$?
        else
            "$bin" "$work/$name" </dev/null >"$out/bin/$name.out" 2>&1 || status=$?
        fi
        scrub <"$out/bin/$name.out" >>"$results"
        echo "== exit $status" >>"$results"
        if [ "$status" -ne 0 ]; then
            echo "run.sh: $p ($a) exited $status" >&2
            failed=$((failed + 1))
        fi
    done
done

echo "results: $results"
if [ "$failed" -ne 0 ]; then
    echo "run.sh: $failed probe run(s) failed; send the results file anyway" >&2
    exit 1
fi
