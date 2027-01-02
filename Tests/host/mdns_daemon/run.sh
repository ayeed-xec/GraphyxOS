#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The whole mDNSResponder and Apple's client library on the host: see test.toml. A lane
# whose tool is missing prints PARTIAL SKIP.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
if [ "$(uname -s)" != Linux ]; then
	echo "mdns_daemon: SKIP: system_linux.c is for Linux only"
	exit 0
fi
mkdir -p "$root/.scratch/mdns_daemon"
dir=${BUILD_DIR:-$(mktemp -d "$root/.scratch/mdns_daemon/run.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
# shellcheck source=Tests/host/mdns_daemon/library.sh
. "$root/Tests/host/mdns_daemon/library.sh" >"$dir/patches.log"

# lane <name> <compiler and flags>. Only the optimized lane has limits for its speed. The program runs in a folder in /tmp, because it goes
# on as nobody, who may not look into the folder of another user.
lane() {
	local out="$dir/$1" place part
	local -a own=() limits=()
	[ "$1" != optimized ] || limits=(speed)
	shift
	objects "$out" "$@"
	"$@" "${flags[@]}" -w -c -o "$out/client_library.o" "$dir/src/mDNSShared/dnssd_clientstub.c"
	for part in "$out"/*.o; do
		case ${part##*/} in client_library.o | daemon_check.o) ;; *) own+=("$part") ;; esac
	done
	place=$(mktemp -d /tmp/mdns_daemon.XXXXXX)
	"$@" -o "$place/mDNSResponder" "${own[@]}"
	"$@" -o "$place/check" "$out"/{daemon_check,client_library,dns,dnssd_ipc.apple}.o
	"$place/check" "$place" "${limits[@]}" || {
		tail -n 50 "$place/daemon.log"
		return 1
	}
}

names=(clang optimized)
lane clang clang -O1 "${clang_sanitizers[@]}" >"$dir/clang.log" 2>&1 &
lanes=($!)
lane optimized clang -O2 >"$dir/optimized.log" 2>&1 &
lanes+=($!)
if command -v gcc-14 >/dev/null 2>&1; then
	names+=(portable)
	# gcc takes no list of functions, so it leaves out the whole check.
	lane portable gcc-14 -O1 "${sanitizers[@]}" -fno-sanitize=bounds >"$dir/portable.log" 2>&1 &
	lanes+=($!)
else
	echo "mdns_daemon: PARTIAL SKIP portable: gcc-14 is not installed"
fi
status=0
for i in "${!lanes[@]}"; do
	wait "${lanes[$i]}" || {
		echo "mdns_daemon: lane ${names[$i]} failed" >&2
		status=1
	}
	cat "$dir/${names[$i]}.log"
done
[ "$status" -eq 0 ] || exit 1
echo "mdns_daemon: 0 failed in every lane"
