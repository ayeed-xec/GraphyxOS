# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by run.sh and fuzz.sh, and by the suites that build on this one, with $root and
# $dir set: the core and the client server of the pinned mDNSResponder with its patch
# series, as forge makes them, and the flags that the daemon is built with.
# shellcheck disable=SC2034,SC2154
suite=$root/Tests/host/mdns_core
pinned=${MDNSRESPONDER_DIR:-$root/Services/mDNSResponder}
patches=${MDNSRESPONDER_PATCHES:-$root/Manifests/mDNSResponder/patches}

"${host_cc:-clang}" -std=gnu11 -O1 -o "$dir/patchseries" "$root/Manifests/mig/patchseries.c"
mkdir "$dir/src"
cp -R "$pinned/mDNSCore" "$pinned/mDNSShared" "$dir/src/"
chmod -R u+w "$dir/src"
while IFS= read -r name || [ -n "$name" ]; do
	case $name in '' | '#'*) continue ;; esac
	(cd "$dir/src" && "$dir/patchseries" -p1 "$patches/$name")
done <"$patches/series"

library=("$dir"/src/mDNSCore/{mDNS,uDNS,DNSCommon,DNSDigest}.c
	"$dir"/src/mDNSShared/{uds_daemon,ClientRequests,dnssd_ipc,GenLinkedList,mDNSDebug}.c)
# What Linux needs, and after it what the daemon has.
flags=(-std=gnu11 -g -fwrapv -D_GNU_SOURCE -DNOT_HAVE_SA_LEN -D__OPEN_SOURCE__
	-DMDNSRESPONDER_SUPPORTS_COMMON_SPS_CLIENT=0
	-DMDNS_NO_STRICT=1 -D_PLATFORM_HAS_STRONG_PRNG_=1 -DNO_PID_FILE
	-I"$dir/src/mDNSCore" -I"$dir/src/mDNSShared"
	-I"$dir/src/mDNSShared/utilities")
ours=(-Wall -Wextra -Werror)

# A name in the core is a short string behind a pointer to a type of 256 bytes, so that
# only ASan, which knows the size of each object, can say what is too far (object-size).
sanitizers=(-fsanitize=address -fsanitize=undefined -fno-sanitize=object-size
	-fno-sanitize-recover=all)
memory=(-fsanitize=memory -fno-omit-frame-pointer -fno-sanitize-recover=all)
clang_sanitizers=("${sanitizers[@]}" "-fsanitize-ignorelist=$suite/sanitizers.txt")

# The files of a suite itself; another one sets its own.
mine=("$suite"/*.c)
# objects <folder> <compiler and flags>: each file by itself, side by side.
objects() {
	local out=$1 file one failed=0
	local -a running=()
	shift
	mkdir "$out"
	for file in "${library[@]}"; do
		"$@" "${flags[@]}" -w -c -o "$out/$(basename "$file" .c).apple.o" "$file" &
		running+=($!)
	done
	for file in "${mine[@]}"; do
		"$@" "${flags[@]}" "${ours[@]}" -c -o "$out/$(basename "$file" .c).o" "$file" &
		running+=($!)
	done
	for one in "${running[@]}"; do
		wait "$one" || failed=1
	done
	return "$failed"
}

# program <folder> <name> <compiler and flags>: the file with this name, and the world.
program() {
	local out=$1 name=$2
	shift 2
	"$@" -o "$out/$name" "$out/$name.o" "$out"/{world,release,dns,client}.o "$out"/*.apple.o
}
