#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Services/launchd/src/mach.c against the in-memory Mach model in mach_stub:
# sanitised and optimised builds, run from fresh directories under .scratch.

set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
cc=${CC:-cc}
run_root="$root/.scratch/mach-run/$(date +%s%N)"
san="$run_root/san"
opt="$run_root/opt"
mkdir -p "$san" "$opt"

warn_flags="-Wall -Wextra -Werror -Wshadow"
stub_includes="-I $root/Tests/host/launchd/mach_stub -I $root/Services/launchd/src"
stub_sources="$root/Tests/host/launchd/mach_stub/bootstrap_protocolServer.c
    $root/Tests/host/launchd/mach_stub/mach_stub.c"
sources="$root/Services/launchd/src/mach.c $root/Services/launchd/src/endpoint.c
    $root/Services/launchd/src/log.c
    $stub_sources $root/Tests/host/launchd/mach_check.c"

# Not a git worktree check: this script only builds and runs.

"$cc" -std=gnu11 -O1 -g -fno-inline $warn_flags -fsanitize=address,undefined \
    -fno-omit-frame-pointer $stub_includes $sources -o "$san/mach_check"
"$san/mach_check"

"$cc" -std=gnu11 -O2 -fno-inline $warn_flags $stub_includes $sources -o "$opt/mach_check"
"$opt/mach_check"

echo "mach: sanitised and optimised builds passed"
