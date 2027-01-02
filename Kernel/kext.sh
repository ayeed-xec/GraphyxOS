#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Build one kernel extension (ADR-P7, design-platform-kexts 7.1): compile the
# component's sources against the Kernel.framework that Kernel/make.sh's
# installhdrs pass installs, add the kmod_info and xnu's C++ start objects from
# the pristine tree, and link an MH_KEXT_BUNDLE with Apple ld64 -kext.

set -euo pipefail

arch=
kframework=
src=
plist=
out=
xnu_src=
module=
libraries=()
includes=()
defines=()
cflags=()
private_first=0
no_module=0
start=
first=()
excludes=()
extra=()
warnings_on=(-Wall -Wextra -Werror)
while [ "$#" -gt 0 ]; do
    case $1 in
        --arch) arch=${2:-}; shift 2 ;;
        --kernel-framework) kframework=${2:-}; shift 2 ;;
        --src) src=${2:-}; shift 2 ;;
        --plist) plist=${2:-}; shift 2 ;;
        --out) out=${2:-}; shift 2 ;;
        --xnu-src) xnu_src=${2:-}; shift 2 ;;
        --module) module=${2:-}; shift 2 ;;
        --no-module) no_module=1; shift ;;
        # Xcode's MODULE_START without a MODULE_STOP: the runtime calls it once the
        # classes are there.
        --start) no_module=1; start=${2:-}; shift 2 ;;
        --library-src) libraries+=("${2:-}"); shift 2 ;;
        --include) includes+=(-I"${2:-}"); shift 2 ;;
        --define) defines+=(-D"${2:-}"); shift 2 ;;
        --cflag) cflags+=("${2:-}"); shift 2 ;;
        --private-first) private_first=1; shift ;;
        --include-first) first+=(-I"${2:-}"); shift 2 ;;
        # The headers of other kexts' classes (Kernel/families.sh). Not ours, so
        # their warnings are not either; ours come from the source folder.
        # They go first: Availability.h there is newer than xnu's.
        --families)
            first+=(-I"${2:-}")
            for prefix in IOKit/pci IOKit/storage IOKit/network IOKit/graphics IOKit/i2c IOKit/usb PCIDriverKit BlockStorageDeviceDriverKit; do
                cflags+=("--system-header-prefix=$prefix/")
            done
            shift 2
            ;;
        --exclude) excludes+=("${2:-}"); shift 2 ;;
        --source) extra+=("${2:-}"); shift 2 ;;
        --vendored) warnings_on=(); shift ;;
        *) echo "error: unknown argument $1" >&2; exit 2 ;;
    esac
done

for value in "$arch" "$kframework" "$src" "$plist" "$out"; do
    [ -n "$value" ] || { echo "usage: $0 --arch <x86_64|arm64> --kernel-framework <dir> --src <dir> --plist <Info.plist> --out <Name>.kext" >&2; exit 2; }
done
case $arch in
    x86_64|arm64) ;;
    *) echo "error: arch must be x86_64 or arm64, not $arch" >&2; exit 2 ;;
esac
if ! [ -d "$kframework/Headers" ] || ! [ -d "$kframework/PrivateHeaders" ]; then
    echo "error: $kframework is not an installed Kernel.framework (Headers and PrivateHeaders missing)" >&2
    exit 1
fi
[ -f "$plist" ] || { echo "error: plist $plist is missing" >&2; exit 1; }
[ -d "$src" ] || { echo "error: source directory $src is missing" >&2; exit 1; }
# A library the kext carries is built with it, so that its code has the same
# kernel flags and landing pads.
sources=("$src"/*.c "$src"/*.cpp)
for library in "${libraries[@]+"${libraries[@]}"}"; do
    [ -d "$library" ] || { echo "error: source directory $library is missing" >&2; exit 1; }
    sources+=("$library"/*.c)
done
for source in "${extra[@]+"${extra[@]}"}"; do
    [ -f "$source" ] || { echo "error: --source $source is missing" >&2; exit 1; }
    sources+=("$source")
done
# A vendored folder may hold a file that another one includes, not a unit.
for exclude in "${excludes[@]+"${excludes[@]}"}"; do
    [ -f "$src/$exclude" ] || { echo "error: --exclude $exclude is not in $src" >&2; exit 1; }
    kept=()
    for source in "${sources[@]}"; do
        [ "$source" = "$src/$exclude" ] || kept+=("$source")
    done
    sources=("${kept[@]}")
done
# The kmod carries the identity the kext's own Info.plist gives it.
plist_string() {
    local line key="" value=""
    while IFS= read -r line; do
        if [ -n "$key" ]; then
            value=${line#$'\t<string>'}
            value=${value%'</string>'}
            [ "$line" = $'\t<string>'"$value</string>" ] || value=""
            break
        fi
        [ "$line" != $'\t<key>'"$1</key>" ] || key=$1
    done <"$plist"
    [ -n "$value" ] || { echo "error: $plist has no $1" >&2; exit 1; }
    printf '%s\n' "$value"
}
bundle_id=$(plist_string CFBundleIdentifier)
bundle_version=$(plist_string CFBundleVersion)
# The paths are used from here and handed to a linker that resolves relative
# -o and member names against its own working directory: pin them now.
kframework=$(cd "$kframework" && pwd -P)
for i in "${!sources[@]}"; do
    case ${sources[$i]} in
        /*) ;;
        *) sources[i]=$PWD/${sources[$i]} ;;
    esac
done
src=$(cd "$src" && pwd -P)
plist=$(cd "$(dirname "$plist")" && pwd -P)/$(basename "$plist")

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"
xnu_inc=()
if [ -n "$xnu_src" ]; then
    [ -d "$xnu_src/EXTERNAL_HEADERS" ] || { echo "error: $xnu_src is not a patched xnu source tree (EXTERNAL_HEADERS missing)" >&2; exit 1; }
    xnu_src=$(cd "$xnu_src" && pwd -P)
    xnu_inc=(-I"$xnu_src/EXTERNAL_HEADERS" -I"$root/Kernel/libcc_kext/include")
fi
# PrivateHeaders first lets a component's private headers win over a public
# header of the same path (libpthread's kern_internal.h needs private
# kern/kern_types.h); the default keeps the public Headers ahead.
if [ "$private_first" = 1 ]; then
    fw_inc=(-I"$kframework/PrivateHeaders" -I"$kframework/Headers")
else
    fw_inc=(-I"$kframework/Headers" -I"$kframework/PrivateHeaders")
fi
fw_inc=("${first[@]+"${first[@]}"}" "${fw_inc[@]}")
# arm64 kexts run from the guarded kext text range (arm_vm_init.c maps
# __PLK_TEXT_EXEC with BTI): every indirect branch target needs a landing pad
# (ADR-167, Tools/ci/check-bti.sh).
arch_flags=()
if [ "$arch" = arm64 ]; then
    arch_flags=(-mbranch-protection=bti)
fi
ld64_bin=$(bash Tools/toolchain/ld64.sh --print-bin)
ld64_tool=$ld64_bin/ld64
[ -x "$ld64_tool" ] || { echo "error: ld64 is missing at $ld64_tool" >&2; exit 1; }
clang_res=$(clang -print-resource-dir)
name=$(basename "$out")
name=${name%.kext}
module=${module:-$name}
objdir=$out.obj
mkdir -p "$objdir" "$out/Contents/MacOS"

# Every source under --src and --library-src, then the kmod declaration (KMOD_EXPLICIT_DECL,
# osfmk/mach/kmod.h:155) and the C++ runtime entry objects from the pristine
# tree (design-kernel-collection 9). EXTERNAL_HEADERS completes the header
# root (design-platform-kexts 2.10).
objs=()
pids=()
jobs=$(getconf _NPROCESSORS_ONLN)
for source in "${sources[@]}"; do
    [ -e "$source" ] || continue
    base=$(basename "$source")
    obj=$objdir/${base%.*}-${base##*.}.o
    # Two folders may have files of one name; one object must not replace the other.
    for built in "${objs[@]+"${objs[@]}"}"; do
        [ "$built" != "$obj" ] || { echo "error: two sources are called $base" >&2; exit 1; }
    done
    if [[ $base == *.cpp ]]; then
        compiler=(clang++)
        lang=(-nostdinc -nostdinc++ -std=gnu++17 -fno-rtti -fno-exceptions -fno-c++-static-destructors)
        # xnu's typed allocators initialise their views the C way, in its headers
        # (IOKit/IOLib.h); xnu builds itself with these off too.
        warnings=(-Wno-c99-designator -Wno-reorder-init-list -Wno-missing-designated-field-initializers)
    else
        compiler=(clang)
        lang=(-nostdinc -std=gnu11)
        warnings=()
    fi
    "${compiler[@]}" --target="$arch"-apple-macos26.5 -mkernel -fapple-kext -O2 \
        "${arch_flags[@]+"${arch_flags[@]}"}" "${lang[@]}" -fno-builtin \
        -fno-common -DKERNEL -DKERNEL_PRIVATE -DAPPLE -DNeXT -DPRIVATE -D__MACHO__=1 \
        -Wno-framework-include-private-from-public \
        "${fw_inc[@]}" \
        "${xnu_inc[@]}" -I"$root/Kernel/xnu/EXTERNAL_HEADERS" -I"$src/include" \
        "${includes[@]}" "${defines[@]}" "${cflags[@]}" \
        -isystem "$root/Libraries/TargetConditionals/include" \
        -isystem "$clang_res/include" "${warnings_on[@]+"${warnings_on[@]}"}" \
        "${warnings[@]+"${warnings[@]}"}" -c "$source" -o "$obj" &
    pids+=("$!")
    objs+=("$obj")
    if [ "${#pids[@]}" -ge "$jobs" ]; then
        wait "${pids[0]}"
        pids=("${pids[@]:1}")
    fi
done
for pid in "${pids[@]+"${pids[@]}"}"; do
    wait "$pid"
done
[ "${#objs[@]}" -gt 0 ] || { echo "error: no sources under $src" >&2; exit 1; }

kmod_info_c=$objdir/kmod_info.c
runtime=(cplus_start cplus_stop)
if [ "$no_module" = 1 ]; then
    # A kext of classes alone has no functions of its own to start and stop, so
    # the runtime's do it, as they do for Xcode's empty MODULE_START.
    runtime+=(c_start c_stop)
    realmain='kmod_start_func_t *_realmain;'
    if [ -n "$start" ]; then
        realmain="extern kern_return_t $start(struct kmod_info *ki, void *data);
kmod_start_func_t *_realmain = $start;"
    fi
    printf '%s\n' \
        '#include <mach/kmod.h>' \
        'extern kern_return_t _start(struct kmod_info *ki, void *data);' \
        'extern kern_return_t _stop(struct kmod_info *ki, void *data);' \
        "$realmain" \
        'kmod_stop_func_t *_antimain;' \
        "KMOD_EXPLICIT_DECL($bundle_id, \"$bundle_version\", _start, _stop);" \
        >"$kmod_info_c"
else
    printf '%s\n' \
        '#include <mach/kmod.h>' \
        "extern kern_return_t ${module}_start(struct kmod_info *ki, void *data);" \
        "extern kern_return_t ${module}_stop(struct kmod_info *ki, void *data);" \
        "KMOD_EXPLICIT_DECL($bundle_id, \"$bundle_version\", ${module}_start, ${module}_stop);" \
        >"$kmod_info_c"
fi
clang --target="$arch"-apple-macos26.5 -mkernel -fapple-kext -nostdinc \
        "${arch_flags[@]+"${arch_flags[@]}"}" \
    -fno-builtin -fno-common -DKERNEL -DKERNEL_PRIVATE -DAPPLE -DNeXT -DPRIVATE \
    -Wno-framework-include-private-from-public \
    "${fw_inc[@]}" \
    "${xnu_inc[@]}" -I"$root/Kernel/xnu/EXTERNAL_HEADERS" \
    -isystem "$root/Libraries/TargetConditionals/include" \
    -isystem "$clang_res/include" -Wall -Wextra -Werror \
    -c "$kmod_info_c" -o "$objdir/kmod_info.o"
objs+=("$objdir/kmod_info.o")
for start in "${runtime[@]}"; do
    obj=$objdir/$start.o
    clang --target="$arch"-apple-macos26.5 -mkernel -fapple-kext -nostdinc \
        "${arch_flags[@]+"${arch_flags[@]}"}" \
        -fno-builtin -fno-common -DKERNEL -DKERNEL_PRIVATE -DAPPLE -DNeXT -DPRIVATE \
        -Wno-framework-include-private-from-public \
        "${fw_inc[@]}" \
        "${xnu_inc[@]}" -I"$root/Kernel/xnu/EXTERNAL_HEADERS" \
        -isystem "$root/Libraries/TargetConditionals/include" \
        -isystem "$clang_res/include" -Wall -Wextra -Werror \
        -c "Kernel/xnu/libkern/kmod/$start.c" -o "$obj"
    objs+=("$obj")
done

"$ld64_tool" -arch "$arch" -kext -platform_version macos 26.5 26.5 \
    "${objs[@]}" -o "$out/Contents/MacOS/$name"
cp "$plist" "$out/Contents/Info.plist"
echo "kext: $out/Contents/MacOS/$name"
