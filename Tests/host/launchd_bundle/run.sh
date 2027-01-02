#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The bundles of XPC services (Services/launchd/src/bundle.c) over a tree in
# memory, with a fuzzer, and xpcproxy.c as a process of root with real files,
# users and groups. Built with AddressSanitizer and UndefinedBehaviorSanitizer,
# and optimised without them. FUZZ_SECONDS (3) and FUZZ_SEED (1) set the fuzzer.
# The second part needs root. SUITE_SUDO=1 takes it with sudo, as CI does.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-}
if [ -z "$dir" ]; then
	mkdir -p "$root/.scratch/launchd_bundle"
	dir=$(mktemp -d "$root/.scratch/launchd_bundle/run.XXXXXX")
fi
mkdir -p "$dir"
cc=${CC:-clang}
fuzz_ms=$((${FUZZ_SECONDS:-3} * 1000))
fuzz_seed=${FUZZ_SEED:-1}

src="$root/Services/launchd/src"
warnings=(-std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Wshadow)
sanitizers=(-O1 -g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined
	-fno-omit-frame-pointer)
includes=(-I"$src" -I"$here/include")
files=("$src/bundle.c" "$src/plist.c" "$src/hash.c" "$src/jobwire.c" "$here/main.c" "$here/bundle_check.c"
	"$here/proxy_check.c")

"$cc" "${warnings[@]}" -O2 -o "$dir/service" "$here/service.c"
"$cc" "${warnings[@]}" "${sanitizers[@]}" "${includes[@]}" -Dmain=xpcproxy_main \
	-c -o "$dir/xpcproxy-asan.o" "$src/xpcproxy.c"
"$cc" "${warnings[@]}" "${sanitizers[@]}" "${includes[@]}" \
	-o "$dir/check-asan" "${files[@]}" "$dir/xpcproxy-asan.o"
"$cc" "${warnings[@]}" -O2 "${includes[@]}" -Dmain=xpcproxy_main \
	-c -o "$dir/xpcproxy-opt.o" "$src/xpcproxy.c"
"$cc" "${warnings[@]}" -O2 "${includes[@]}" \
	-o "$dir/check-opt" "${files[@]}" "$dir/xpcproxy-opt.o"

as_root=()
if [ "$(id -u)" -ne 0 ] && [ "${SUITE_SUDO:-0}" = 1 ]; then
	as_root=(sudo -n)
fi

# Another user has to reach the trees, and .scratch may be closed to it. Root makes
# them: xpcproxy refuses a bundle below a directory of some third user.
trees_for_root()
{
	real=()
	if [ "$(id -u)" -eq 0 ] || [ "${#as_root[@]}" -gt 0 ]; then
		tree=$(${as_root[@]+"${as_root[@]}"} mktemp -d "${TMPDIR:-/tmp}/launchd_bundle.XXXXXX")
		${as_root[@]+"${as_root[@]}"} chmod 755 "$tree"
		tree=$(cd "$tree" && pwd -P)
		real=("$tree" "$dir/service")
	fi
}

trees_for_root
${as_root[@]+"${as_root[@]}"} env ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
	"$dir/check-asan" "$fuzz_ms" "$fuzz_seed" ${real[@]+"${real[@]}"}
trees_for_root
${as_root[@]+"${as_root[@]}"} "$dir/check-opt" 500 "$fuzz_seed" ${real[@]+"${real[@]}"}
if [ "${#real[@]}" -eq 0 ]; then
	echo "launchd_bundle: PARTIAL SKIP xpcproxy: real users and files need root (SUITE_SUDO=1)"
fi
echo "launchd_bundle: both builds passed"
