#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The P3 probe kext (design-platform-kexts P3, milestone E2-lite): run xnu's
# installhdrs pass (Kernel/make.sh), then build Tests/kexts/probe with
# Kernel/kext.sh against the installed Kernel.framework. The checks are the
# ones the design names: the kext links, its undefined symbols are the 2.7
# KPI set (plus what xnu's own C++ start objects are allowed to pull in), it
# is an MH_KEXT_BUNDLE, and its Info.plist is in place.
#
# Needs what Kernel/make.sh needs: FORGE, and the stage-1 build tools and LLVM
# on PATH. Every check that can fail is counted; the last line is the count
# (test.toml's expect).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/kexts/probe
base=${BUILD_DIR:-$root/.scratch}/kext-probe
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1

pass=0
fail=0
ok() {
    pass=$((pass + 1))
}
bad() {
    fail=$((fail + 1))
    echo "FAIL: $*" >&2
}

for tool in clang clang++ llvm-nm; do
    command -v "$tool" >/dev/null || {
        echo "kext-probe: $tool is not on PATH (needs the stage-1 LLVM)" >&2
        exit 1
    }
done
[ -n "${FORGE:-}" ] || {
    echo "kext-probe: FORGE is not set (Kernel/make.sh needs it)" >&2
    exit 1
}

run=$base/headers
framework=$run/x86_64-graphyx/xnu/dst/System/Library/Frameworks/Kernel.framework/Versions/A
if [ ! -d "$framework/PrivateHeaders" ]; then
    bash "$root/Kernel/make.sh" x86_64 "$run" installhdrs >"$work/installhdrs.log" 2>&1
fi
if [ ! -d "$framework/PrivateHeaders" ]; then
    bad "installhdrs produced no Kernel.framework PrivateHeaders under $run"
    tail -n 15 "$work/installhdrs.log" >&2 || true
    echo "kext-probe: $pass passed, $fail failed"
    exit 1
fi
ok

if bash "$root/Kernel/kext.sh" --arch x86_64 --kernel-framework "$framework" \
    --src "$here" --plist "$here/Info.plist" --out "$work/probe.kext" \
    >"$work/kext.log" 2>&1; then
    ok
else
    bad "Kernel/kext.sh linked the probe kext"
    cat "$work/kext.log" >&2
    echo "kext-probe: $pass passed, $fail failed"
    exit 1
fi

binary=$work/probe.kext/Contents/MacOS/probe
if [ -f "$binary" ]; then ok; else bad "the kext bundle has Contents/MacOS/probe"; fi
if cmp -s "$here/Info.plist" "$work/probe.kext/Contents/Info.plist"; then ok; else bad "Info.plist copied verbatim"; fi

# The bundle filetype is MH_KEXT_BUNDLE (11) at offset 12 of the Mach-O 64
# header (magic, cputype, cpusubtype, filetype); llvm-nm -u is the real gate:
# only the 2.7 KPI symbols and the C++ runtime's own references may be
# undefined.
magic_ft=$(od -An -tu4 -j12 -N4 --endian=little "$binary" | tr -d ' ')
if [ "$magic_ft" = "11" ]; then ok; else bad "Mach-O filetype is $magic_ft, expected 11 (MH_KEXT_BUNDLE)"; fi

undefined=$(llvm-nm -u -j "$binary" 2>/dev/null | sort -u)
if [ -z "$undefined" ]; then
    bad "llvm-nm read no undefined symbols from $binary (corrupt or missing?)"
fi
allowed=(_kprintf _probe_start _probe_stop)
unexpected=0
while IFS= read -r sym; do
    [ -n "$sym" ] || continue
    found=0
    for a in "${allowed[@]}"; do
        [ "$sym" = "$a" ] && found=1 && break
    done
    if [ "$found" -eq 0 ]; then
        bad "undefined symbol outside the 2.7 set: $sym"
        unexpected=1
    fi
done <<<"$undefined"
[ "$unexpected" -eq 0 ] && ok

echo "kext-probe: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
