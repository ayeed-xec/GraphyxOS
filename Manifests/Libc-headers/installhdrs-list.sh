#!/bin/bash
# SPDX-License-Identifier: APSL-2.0
# Copyright (c) Apple Inc. All rights reserved.
# Copyright (c) 2026 The GRAPHYX Authors
#
# The `features` function below restates the part of Libc's
# xcodescripts/generate_features.pl that headers.sh asks for, so this file
# carries Libc's licence (ADR-39). That script has no notice of its own; the
# licence is the one Libc's sources state.

# Writes Manifests/Libc-headers/installhdrs.txt, the install list forge stages
# Libc's headers from, out of Apple's own description of the install. Run it
# when the Libc pin moves; nothing in a build runs it.
#
#   Manifests/Libc-headers/installhdrs-list.sh <new work directory> ><new list>
#
# The description has two parts.
#
# xcodescripts/headers.sh installs most of them. It is bash, so this runs it
# for a macOS build of each architecture into the work directory and reads
# its `set -x` trace: every `install`, the one `mv`, and the files it then
# gives to `ed` and to `unifdef`. Three things it calls are replaced:
#   - generate_features.pl is Perl, which a build here may not run. headers.sh
#     asks it two questions, `--bash` (the features of the platform as shell
#     variables) and `--unifdef` (the unifdef flags they stand for); the
#     `features` function below answers both from the same file under
#     Platforms/. It does not write libc-features.h.
#   - ed and unifdef do nothing, so the trace names their files and the
#     flags, and forge does both when it stages: the list's `strip` line is what
#     ed does (delete the lines from //Begin-Libc to //End-Libc,
#     strip-header.ed), and the list names the headers ed was given in a
#     comment.
#   - rm does nothing: no file is removed (AGENTS.md).
#
# Libc.xcodeproj installs the rest: the Headers build phases of the targets
# libsystem_darwin.dylib and libsystem_collections, whose private headers go
# to usr/local/include/os (DARWIN_PRIVATE_HEADERS_FOLDER_PATH in libc.xcconfig,
# PRIVATE_HEADERS_FOLDER_PATH in collections.xcconfig). A phase names a header
# without its folder, so each is looked for in the folders of its target.
#
# As for xnu-headers, System.framework's PrivateHeaders is staged without the
# Versions/B level, and the copy headers.sh puts in Kernel.framework, which
# only a kernel extension reads, is left out.

set -euo pipefail
export LC_ALL=C

self=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/$(basename "${BASH_SOURCE[0]}")
tree=$(cd "$(dirname "$self")/../.." && pwd -P)
libc=$tree/Libraries/Libc

# What headers.sh asks generate_features.pl, for macOS: $1 is --bash or
# --unifdef, the architecture is the first of $ARCHS.
features() {
    local file line name re='^[[:space:]]*([^= ]+)[[:space:]]*=[[:space:]]*([0-9])'
    local -A on=()
    if [ "${VARIANT_PLATFORM_NAME:-}" != macosx ]; then
        echo "error: only the macosx platform is described here" >&2
        return 1
    fi
    file=$libc/Platforms/macosx/Makefile.${ARCHS%% *}.inc
    [ -f "$file" ] || file=$libc/Platforms/macosx/Makefile.inc
    while IFS= read -r line; do
        case $line in
            *'#'*) continue ;;
            .*)
                echo "error: $file: a directive this script does not read: $line" >&2
                return 1
                ;;
        esac
        if [[ $line =~ $re ]]; then
            if [ "${BASH_REMATCH[2]}" = 1 ]; then
                on[${BASH_REMATCH[1]}]=1
            else
                unset "on[${BASH_REMATCH[1]}]"
            fi
        fi
    done <"$file"
    case $1 in
        --bash)
            for name in "${!on[@]}"; do printf '%s=1 ' "$name"; done
            echo
            ;;
        --unifdef)
            # -D<macro> when the feature is on. macOS keeps /etc/localtime and
            # has the zoneinfo link, and this is not the DriverKit SDK pass.
            flag() { if [ -n "$2" ]; then printf ' -D%s' "$1"; else printf ' -U%s' "$1"; fi; }
            flag UNIFDEF_BLOCKS 1
            flag UNIFDEF_DRIVERKIT "${DRIVERKITSDK+1}"
            flag UNIFDEF_LEGACY_64_APIS "${on[FEATURE_LEGACY_64_APIS]:-}"
            flag UNIFDEF_LEGACY_RUNE_APIS "${on[FEATURE_LEGACY_RUNE_APIS]:-}"
            flag UNIFDEF_LEGACY_UTMP_APIS "${on[FEATURE_LEGACY_UTMP_APIS]:-}"
            flag UNIFDEF_MOVE_LOCALTIME "${on[FEATURE_MOVE_LOCALTIME]:-}"
            flag UNIFDEF_POSIX_ILP32_ALLOW "${on[FEATURE_POSIX_ILP32_ALLOW]:-}"
            flag UNIFDEF_TZDIR_SYMLINK 1
            echo
            ;;
        *)
            echo "error: headers.sh asked for '$1', which this script does not answer" >&2
            return 1
            ;;
    esac
}

if [ "${1:-}" = --features ]; then
    features "${2:-}"
    exit
fi

if [ "$#" -ne 1 ] || [ -e "$1" ]; then
    echo "usage: $0 <new work directory> ><new list>" >&2
    exit 2
fi
mkdir -p "$1"
work=$(cd "$1" && pwd -P)

# Libc's tree as headers.sh sees it: every entry is a link to the real one,
# but for generate_features.pl.
src=$work/src
mkdir "$src" "$src/xcodescripts"
for entry in "$libc"/*; do
    [ "${entry##*/}" = xcodescripts ] || ln -s "$entry" "$src/"
done
for entry in "$libc"/xcodescripts/*; do
    [ "${entry##*/}" = generate_features.pl ] || ln -s "$entry" "$src/xcodescripts/"
done
printf '#!/bin/bash\nexec bash %q --features "$@"\n' "$self" >"$src/xcodescripts/generate_features.pl"
chmod +x "$src/xcodescripts/generate_features.pl"

ed() { :; }
unifdef() { :; }
rm() { :; }
export -f ed unifdef rm

for arch in x86_64 arm64; do
    dst=$work/$arch/dst
    mkdir -p "$dst"
    if ! env -u DRIVERKIT -u DRIVERKITSDK SRCROOT="$src" DSTROOT="$dst" DEPLOYMENT_LOCATION=YES \
        SDK_INSTALL_HEADERS_ROOT='' PLATFORM_NAME=macosx VARIANT_PLATFORM_NAME=macosx ARCHS="$arch" \
        bash "$src/xcodescripts/headers.sh" >"$work/$arch/out.txt" 2>"$work/$arch/trace.txt"; then
        echo "error: headers.sh failed for $arch; its trace is $work/$arch/trace.txt" >&2
        exit 1
    fi

    # A path below the install root, as the list writes it.
    below() {
        local path=${1#"$dst"}
        path=${path//\/\//\/}
        printf '%s\n' "${path#/}"
    }
    unset from edited filter
    declare -A from=() edited=() filter=()
    while IFS= read -r line; do
        read -ra w <<<"$line"
        case "${w[0]:-} ${w[1]:-}" in
            # + install -m <mode> <source>... <directory>
            '+ install')
                to=$(below "${w[-1]}")
                for ((i = 4; i < ${#w[@]} - 1; i++)); do
                    case ${w[i]} in
                        "$src"/*) from[$to/${w[i]##*/}]=${w[i]#"$src/"} ;;
                        *)
                            echo "error: $arch: ${w[i]} is installed from outside the sources" >&2
                            exit 1
                            ;;
                    esac
                done
                ;;
            # + mv <installed file> <directory>
            '+ mv')
                old=$(below "${w[2]}")
                if [ ! -d "${w[3]}" ] || [ -z "${from[$old]:-}" ]; then
                    echo "error: $arch: cannot follow '$line'" >&2
                    exit 1
                fi
                from[$(below "${w[3]}")/${old##*/}]=${from[$old]}
                unset "from[$old]"
                ;;
            # + ed - <installed file>
            '+ ed') edited[$(below "${w[3]}")]=1 ;;
            # + unifdef <flag>... <installed file>.orig
            '+ unifdef')
                filter[$(below "${w[-1]%.orig}")]=1
                printf '%s\n' "${w[*]:2:${#w[@]}-3}" >>"$work/flags"
                ;;
        esac
    done <"$work/$arch/trace.txt"

    for to in "${!from[@]}"; do
        set=-
        [ -z "${filter[$to]:-}" ] || set=features
        stripped=${edited[$to]:-}
        case $to in
            usr/include/* | usr/local/include/*) place=$to ;;
            System/Library/Frameworks/System.framework/Versions/B/PrivateHeaders/*)
                place=System/Library/Frameworks/System.framework/PrivateHeaders/${to#*/PrivateHeaders/}
                ;;
            System/Library/Frameworks/Kernel.framework/*) continue ;;
            *)
                echo "error: $arch: $to is a place this script has no rule for" >&2
                exit 1
                ;;
        esac
        printf '%s %s %s\n' "$set" "$place" "${from[$to]}" >>"$work/rows.$arch"
        [ -z "$stripped" ] || printf '%s\n' "$place" >>"$work/edited"
    done
done

# The Headers build phases. project.pbxproj names the phases of a target, the
# files of a phase, and for each file whether it is Private (installed),
# Public (none is) or neither (not installed).
project=$libc/Libc.xcodeproj/project.pbxproj
declare -A header=() files=() owner=()
section='' phase='' seen=''
id='[0-9A-F]{24}'
file_re="^[[:space:]]*($id) /\* (.+) in Headers \*/ = \{isa = PBXBuildFile;.*ATTRIBUTES = \(([A-Za-z, ]*)\)"
phase_re="^[[:space:]]*($id) /\* Headers \*/ = \{"
entry_re="^[[:space:]]*($id) /\* .+ in Headers \*/,"
uses_re="^[[:space:]]*($id) /\* Headers \*/,"
name_re='^[[:space:]]*name = "?([^";]+)"?;'
while IFS= read -r line; do
    case $line in
        '/* Begin '*) section=${line#'/* Begin '} section=${section%' section */'} ;;
        *'in Headers */ = {isa = PBXBuildFile;'*)
            if [[ $line =~ $file_re ]]; then
                case ${BASH_REMATCH[3]} in
                    *Public*)
                        echo "error: ${BASH_REMATCH[2]} is a Public header, which this script has no rule for" >&2
                        exit 1
                        ;;
                    *Private*) header[${BASH_REMATCH[1]}]=${BASH_REMATCH[2]} ;;
                esac
            fi
            ;;
        *'/* Headers */ = {')
            [[ $section == PBXHeadersBuildPhase && $line =~ $phase_re ]] && phase=${BASH_REMATCH[1]}
            ;;
        *'in Headers */,')
            [[ $section == PBXHeadersBuildPhase && $line =~ $entry_re ]] && files[$phase]+=" ${BASH_REMATCH[1]}"
            ;;
        *'/* Headers */,')
            [[ $section == PBXNativeTarget && $line =~ $uses_re ]] && seen=${BASH_REMATCH[1]}
            ;;
        *'name = '*)
            if [[ $section == PBXNativeTarget && -n $seen && $line =~ $name_re ]]; then
                owner[${BASH_REMATCH[1]}]=$seen
                seen=''
            fi
            ;;
    esac
done <"$project"

# <target> <installed folder> <source folder>...
phase_rows() {
    local target=$1 to=$2 file name folder found
    shift 2
    if [ -z "${owner[$target]:-}" ]; then
        echo "error: $project has no Headers phase for the target $target" >&2
        return 1
    fi
    for file in ${files[${owner[$target]}]:-}; do
        name=${header[$file]:-}
        [ -n "$name" ] || continue
        found=''
        for folder in "$@"; do
            [ -f "$libc/$folder/$name" ] || continue
            if [ -n "$found" ]; then
                echo "error: $target: $name is in both $found and $folder" >&2
                return 1
            fi
            found=$folder
        done
        if [ -z "$found" ]; then
            echo "error: $target: $name is in none of: $*" >&2
            return 1
        fi
        printf '%s %s/%s %s/%s\n' - "$to" "$name" "$found" "$name"
    done
}
{
    phase_rows libsystem_darwin.dylib usr/local/include/os libdarwin/h os
    phase_rows libsystem_collections usr/local/include/os collections/PublicHeader
} >"$work/rows.phases"

for arch in x86_64 arm64; do
    sort -u "$work/rows.$arch" "$work/rows.phases" >"$work/rows.$arch.sorted"
    twice=$(while read -r _ to _; do printf '%s\n' "$to"; done <"$work/rows.$arch.sorted" | uniq -d)
    if [ -n "$twice" ]; then
        echo "error: $arch: installed from two sources: $twice" >&2
        exit 1
    fi
done
sort -u "$work/flags" >"$work/flags.sorted"
if [ "$(wc -l <"$work/flags.sorted")" -ne 1 ]; then
    echo "error: headers.sh ran unifdef with more than one flag list, or never" >&2
    exit 1
fi

cat <<'HEADER'
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The headers Apple's Libc installs on macOS, as `forge` stages them
# (Tools/forge/src/install.rs has the format). Written by
# Manifests/Libc-headers/installhdrs-list.sh from what Libc's own
# xcodescripts/headers.sh does and from the Headers build phases of
# Libc.xcodeproj; do not edit by hand.
#
# `features` is the unifdef headers.sh runs over the headers that name one of
# its macros. `strip` is what it does first with xcodescripts/strip-header.ed:
# the lines from //Begin-Libc to //End-Libc, which only the library's own
# build may see, are left out. These headers have such lines:
HEADER
sort -u "$work/edited" | while read -r to; do
    printf '#   %s\n' "$to"
done
echo
printf 'set features %s\n' "$(cat "$work/flags.sorted")"
echo 'strip //Begin-Libc //End-Libc'
echo
{
    comm -12 "$work/rows.x86_64.sorted" "$work/rows.arm64.sorted" | while read -r set to source; do
        printf '* %s %s %s\n' "$set" "$to" "$source"
    done
    for arch in x86_64 arm64; do
        other=arm64
        [ "$arch" = arm64 ] && other=x86_64
        comm -23 "$work/rows.$arch.sorted" "$work/rows.$other.sorted" | while read -r set to source; do
            printf '%s %s %s %s\n' "$arch" "$set" "$to" "$source"
        done
    done
} | sort -k3,3 -k1,1
