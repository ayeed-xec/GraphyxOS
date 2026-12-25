#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Writes Manifests/xnu-headers/installhdrs.txt, the install list forge stages the
# kernel's user headers from, out of what xnu's own Makefiles did. Run it when
# the xnu pin moves; nothing in a build runs it.
#
#   FORGE=<forge> Kernel/make.sh x86_64 <run> installhdrs VERBOSE=YES
#   FORGE=<forge> Kernel/make.sh arm64  <run> installhdrs VERBOSE=YES
#   Manifests/xnu-headers/installhdrs-list.sh <run> ><new list>
#
# With VERBOSE=YES make prints each header's unifdef command, its flags, the
# source it read and the path it installed to. A header whose text is only
# comments once unifdef has run is never installed (MakeInc.rule tests the
# decommented file), so a row is kept only when the file is in DSTROOT.
#
# The rows kept are the ones a user-space build reads: usr/include,
# usr/local/include, System.framework's PrivateHeaders and the headers xnu
# gives IOKit.framework. A framework's are staged at <name>.framework/Headers
# and PrivateHeaders, without the Versions level and the links that lead to
# it, which only an installed framework needs. Kernel.framework and
# DriverKit.framework, which a kernel extension or a driver builds against,
# are left out.

set -euo pipefail

if [ "$#" -ne 1 ] || [ ! -d "$1" ]; then
    echo "usage: $0 <run directory of Kernel/make.sh ... installhdrs VERBOSE=YES>" >&2
    exit 2
fi
run=$(cd "$1" && pwd -P)
work=$(mktemp -d "$run/installhdrs-list.XXXXXX")

# The name of a flag set, from the flags that tell the sets apart.
set_name() {
    local flags=" $1 " name
    # One test per flag: two flags side by side share the space between them,
    # so a single pattern naming both would not match.
    has() { case $flags in *" $1 "*) return 0 ;; esac; return 1; }
    if has -t; then
        name=modulemap
        if has -DPRIVATE; then name=modulemap-private; fi
    elif has -UPRIVATE && has -DMODULES_SUPPORTED; then
        name=public
    elif has -DPRIVATE && has -DMODULES_SUPPORTED; then
        name=local
    elif has -DPRIVATE && has -UMODULES_SUPPORTED; then
        name=private
    else
        echo "error: no name for the unifdef flags:$flags" >&2
        return 1
    fi
    if has -DIOKIT; then name=$name-iokit; fi
    printf '%s\n' "$name"
}

for arch in x86_64 arm64; do
    log=$run/$arch-graphyx/make.log
    src=$run/$arch-graphyx/xnu/src/
    dst=$run/$arch-graphyx/xnu/dst/
    if [ ! -f "$log" ] || [ ! -d "$dst" ]; then
        echo "error: $run holds no installhdrs run for $arch" >&2
        exit 1
    fi
    while IFS= read -r line; do
        read -ra w <<<"$line"
        from='' to='' flags=''
        for ((i = 1; i < ${#w[@]}; i++)); do
            if [ -z "$from" ]; then
                if [ "${w[i]}" = ">" ]; then
                    from=${w[i - 1]}
                    flags=${w[*]:1:i-2}
                fi
            elif [ "${w[i]}" = install ] && [[ ${w[i + 3]} == *.unifdef.* ]]; then
                to=${w[i + 4]}
                break
            fi
        done
        [ -n "$to" ] || continue
        to=${to#"$dst"}
        while [[ $to == /* ]]; do to=${to#/}; done
        to=${to//\/\//\/}
        to=${to//\/.\//\/}
        # A framework's versioned folder is staged without the version, the
        # path its Headers symlink gives it on an installed system.
        installed=$to
        case $to in
            usr/include/* | usr/local/include/*) ;;
            System/Library/Frameworks/System.framework/Versions/B/PrivateHeaders/*)
                to=System/Library/Frameworks/System.framework/PrivateHeaders/${to#*/PrivateHeaders/}
                ;;
            System/Library/Frameworks/IOKit.framework/Versions/A/*)
                to=System/Library/Frameworks/IOKit.framework/${to#*/Versions/A/}
                ;;
            *) continue ;;
        esac
        [ -f "$dst$installed" ] || continue
        case $from in
            "$src"*)
                from=${from#"$src"}
                from=${from//\/\//\/}
                # a/b/../c is a/c: the Makefiles reach a sibling folder this way.
                while [[ $from =~ ^(.*/)?[^/.][^/]*/\.\./(.*)$ ]]; do
                    from=${BASH_REMATCH[1]}${BASH_REMATCH[2]}
                done
                ;;
            # A file the build wrote beside the Makefile: forge generates it.
            */*)
                echo "error: $arch: $to is installed from $from, outside the sources" >&2
                exit 1
                ;;
            *) from=gen:$(basename "$(dirname "$to")")/$from ;;
        esac
        name=$(set_name "$flags")
        printf '%s %s\n' "$name" "$flags" >>"$work/sets.$arch"
        printf '%s %s %s\n' "$name" "$to" "$from" >>"$work/rows.$arch"
    done < <(grep -F ' > ./' "$log" | grep -F "install -m 0444" | grep -F "$dst")
    sort -u "$work/rows.$arch" >"$work/rows.$arch.sorted"
done

sort -u "$work/sets.x86_64" "$work/sets.arm64" >"$work/sets"
names=$(while read -r name _; do printf '%s\n' "$name"; done <"$work/sets" | sort | uniq -d)
[ -z "$names" ] || {
    echo "error: one set name stands for two flag lists: $names" >&2
    exit 1
}

cat <<'HEADER'
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The user headers xnu installs, as `forge` stages them (Tools/forge/src/install.rs
# has the format). Written by Manifests/xnu-headers/installhdrs-list.sh from
# xnu's own `make installhdrs`; do not edit by hand. Tests/xnu-headers compares
# what this list stages with what that make run installs.

HEADER
while read -r name flags; do
    printf 'set %s %s\n' "$name" "$flags"
done <"$work/sets"
echo
{
    comm -12 "$work/rows.x86_64.sorted" "$work/rows.arm64.sorted" | while read -r name to from; do
        printf '* %s %s %s\n' "$name" "$to" "$from"
    done
    for arch in x86_64 arm64; do
        other=arm64
        [ "$arch" = arm64 ] && other=x86_64
        comm -23 "$work/rows.$arch.sorted" "$work/rows.$other.sorted" | while read -r name to from; do
            printf '%s %s %s %s\n' "$arch" "$name" "$to" "$from"
        done
    done
} | sort -k3,3 -k1,1
