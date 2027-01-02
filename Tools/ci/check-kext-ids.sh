#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ADR-840: a name that other software looks up is the one macOS has, and what
# says who made a thing is ours. Tools/ci/mac-kext-ids.txt has the identifier
# of each kext we wrote (Kernel/Extensions/<name>/Info.plist with our SPDX
# line), and this gate holds the tree to it. A kext that stands in for one of
# macOS has Apple's identifier and says in CFBundleGetInfoString that GRAPHYX
# made it; a kext macOS does not have never has an identifier under com.apple.
# A line of the list without a kext fails as well.
#
# The versions of dynamic libraries are held by Tests/host/manifest_versions.
#
# Plain bash: no sed or awk (Tools/ci/check-host-tools.sh).
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

kexts=Tools/ci/mac-kext-ids.txt
status=0

bad() {
    echo "check-kext-ids: $*" >&2
    status=1
}

# plist_strings <file> <key>: every string that follows <key>key</key>.
plist_strings() {
    local line take=0
    while IFS= read -r line; do
        if [[ $take -eq 1 && $line =~ \<string\>(.*)\</string\> ]]; then
            printf '%s\n' "${BASH_REMATCH[1]}"
        fi
        take=0
        [[ $line == *"<key>$2</key>"* ]] && take=1
    done <"$1"
}

[[ -f $kexts ]] || {
    echo "check-kext-ids: no $kexts" >&2
    exit 1
}

declare -A want_id=() whose_of=() found=()
open=0
while IFS=$'\t' read -r dir id whose why; do
    [[ -z $dir || $dir == \#* ]] && continue
    if [[ -z $id || -z $whose || -z $why ]]; then
        bad "$kexts: '$dir' does not have four fields"
        continue
    fi
    [[ -z ${want_id[$dir]+x} ]] || bad "$kexts: $dir is listed twice"
    want_id[$dir]=$id
    whose_of[$dir]=$whose
    case $whose in
        apple) [[ $id == com.apple.* ]] || bad "$kexts: $dir is apple, and $id is not under com.apple" ;;
        ours) [[ $id != com.apple.* ]] || bad "$kexts: $dir is ours, and $id is under com.apple" ;;
        open)
            [[ $id != com.apple.* ]] || bad "$kexts: $dir is open, and $id is under com.apple"
            open=$((open + 1))
            ;;
        *) bad "$kexts: $dir: '$whose' is not apple, ours or open" ;;
    esac
done <"$kexts"

plists=0
for plist in Kernel/Extensions/*/Info.plist; do
    [[ -f $plist ]] || continue
    # Ours have our SPDX line; the plists of Apple's families are Apple's.
    grep -q 'SPDX-License-Identifier: BSD-2-Clause' "$plist" || continue
    dir=${plist#Kernel/Extensions/}
    dir=${dir%/Info.plist}
    plists=$((plists + 1))
    found[$dir]=1
    if [[ -z ${want_id[$dir]+x} ]]; then
        bad "$plist: $dir is not in $kexts"
        continue
    fi
    count=0
    while IFS= read -r id; do
        count=$((count + 1))
        [[ $id == "${want_id[$dir]}" ]] ||
            bad "$plist: CFBundleIdentifier $id, $kexts has ${want_id[$dir]}"
    done <<<"$(plist_strings "$plist" CFBundleIdentifier)"
    [[ $count -gt 0 ]] || bad "$plist: no CFBundleIdentifier"
    if [[ ${whose_of[$dir]} == apple ]]; then
        info=$(plist_strings "$plist" CFBundleGetInfoString)
        [[ $info == *GRAPHYX* ]] ||
            bad "$plist: has Apple's identifier, so CFBundleGetInfoString must say that GRAPHYX made or built it"
    fi
done
for dir in "${!want_id[@]}"; do
    [[ -n ${found[$dir]+x} ]] || bad "$kexts: there is no Kernel/Extensions/$dir/Info.plist of ours"
done

[[ $status -eq 0 ]] || exit 1
echo "check-kext-ids: $plists kexts ($open open)"
