#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Services/launchd: property lists, definitions, the state machine, domains and
# the runtime against a fake platform, and the Mach layer against a model of
# Mach ports. Each is built twice into a fresh directory under
# .scratch/launchd/, once with AddressSanitizer and UndefinedBehaviorSanitizer
# and once optimised without them.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
mkdir -p "$root/.scratch/launchd"
dir=$(mktemp -d "$root/.scratch/launchd/run.XXXXXX")
cc=${CC:-clang}

src="$root/Services/launchd/src"
core=("$src/map.c" "$src/timer.c" "$src/plist.c" "$src/log.c" "$src/service.c" "$src/domain.c"
	"$src/runtime.c" "$src/process.c" "$src/usage.c" "$src/spawn.c" "$src/jobwire.c" "$src/endpoint.c"
	"$src/target.c" "$src/access.c" "$src/environment.c" "$src/overrides.c" "$src/manage.c"
	"$src/store.c" "$src/control.c" "$src/control_wire.c" "$src/demand.c" "$src/calendar.c"
	"$src/watch.c" "$src/sockets.c" "$src/sockets_wire.c"
	"$src/activity.c" "$src/shutdown.c" "$src/transaction.c" "$src/coalition.c" "$src/exits.c")
tests=("$here/check.c" "$here/definition.c" "$here/state.c"
	"$here/runtime_check.c" "$here/fake_platform.c"
	"$here/jobwire_check.c" "$here/endpoint_check.c" "$here/map_check.c"
	"$here/process_check.c" "$here/manage_check.c" "$here/model_check.c"
	"$here/whole_check.c" "$here/activity_check.c" "$here/../launchd_control/message.c")

"$cc" -std=gnu11 -O1 -g -fno-inline -Wall -Wextra -Werror -Wshadow \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer -I"$src" -I"$here" -I"$here/../launchd_control" \
	-o "$dir/check-asan" "${core[@]}" "${tests[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/check-asan"

# The engine for conditions, with a calendar, a watcher and sockets that the test plays.
demand=()
for file in "${core[@]}"; do
	case $file in
	*/calendar.c | */watch.c | */sockets.c) ;;
	*) demand+=("$file") ;;
	esac
done
demand+=("$here/fake_platform.c" "$here/demand_check.c")
"$cc" -std=gnu11 -O1 -g -fno-inline -Wall -Wextra -Werror -Wshadow \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer -I"$src" -I"$here" -o "$dir/demand-asan" "${demand[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/demand-asan"
"$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wshadow -DRUNS=600 \
	-I"$src" -I"$here" -o "$dir/demand-opt" "${demand[@]}"
"$dir/demand-opt"

# The Mach layer, src/mach.c, against the in-memory Mach model in mach_stub/.
mach=("$src/mach.c" "$src/map.c" "$src/endpoint.c" "$src/log.c" "$here/mach_stub/mach_stub.c"
	"$here/mach_stub/bootstrap_protocolServer.c" "$here/mach_check.c")
"$cc" -std=gnu11 -O1 -g -fno-inline -Wall -Wextra -Werror -Wshadow \
	-fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-fno-omit-frame-pointer -I"$here/mach_stub" -I"$src" -idirafter "$root/Manifests/Libc/include" \
	-o "$dir/mach-asan" "${mach[@]}"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 "$dir/mach-asan"
"$cc" -std=gnu11 -O2 -fno-inline -Wall -Wextra -Werror -Wshadow \
	-I"$here/mach_stub" -I"$src" -idirafter "$root/Manifests/Libc/include" \
	-o "$dir/mach-opt" "${mach[@]}"
"$dir/mach-opt" >/dev/null

"$cc" -std=gnu11 -O2 -fno-inline -Wall -Wextra -Werror -Wshadow \
	-I"$src" -I"$here" -I"$here/../launchd_control" -o "$dir/check-opt" "${core[@]}" "${tests[@]}"
"$dir/check-opt" >/dev/null
echo "launchd: optimised build passed"
