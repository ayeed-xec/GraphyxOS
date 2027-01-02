# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by run.sh and fuzz.sh with $root and $dir set: the pinned libDER with its
# patch series, as forge makes it, and the headers it is built against.
# shellcheck disable=SC2034,SC2154
suite=$root/Tests/host/libDER
pinned=$root/Libraries/libDER
place=OSX/libsecurity_keychain/libDER/libDER
patches=$root/Manifests/libDER/patches

"${host_cc:-clang}" -std=gnu11 -O1 -o "$dir/patchseries" "$root/Manifests/mig/patchseries.c"
mkdir "$dir/include"
cp -R "$pinned" "$dir/src"
chmod -R u+w "$dir/src"
while IFS= read -r patch; do
	case $patch in '' | '#'*) continue ;; esac
	(cd "$dir/src" && "$dir/patchseries" -p1 "$patches/$patch")
done <"$patches/series"
# Only this folder of xnu's external headers: the others would hide the host's.
ln -s "$root/Kernel/xnu/EXTERNAL_HEADERS/libDER" "$dir/include/libDER"

library=("$dir/src/$place"/*.c)
common=(-std=gnu11 -g -Wall -Wextra -Werror -isystem "$dir/include" '-D__unused=__attribute__((unused))')
