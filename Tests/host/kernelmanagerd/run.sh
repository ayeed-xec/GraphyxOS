#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# kernelmanagerd on the host, against a kernel that takes its check-in, refuses it or is
# not there. The source is the one of the system; its request keys are the kernel's.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/kernelmanagerd.XXXXXX")"

flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
       "-fsanitize=address,undefined" -fno-sanitize-recover=all
       -I "$here/include" -I "$root/Kernel/xnu/libkern")

check() { # <compiler>
    "$1" "${flags[@]}" -Dmain=kernelmanagerd_main -c -o "$out/$1-daemon.o" \
        "$root/Services/kernelmanagerd/kernelmanagerd.c"
    "$1" "${flags[@]}" -c -o "$out/$1-check.o" "$here/check.c"
    "$1" "${flags[@]}" -o "$out/$1-check" "$out/$1-check.o" "$out/$1-daemon.o"
    # What the daemon says of a refusal goes to standard error; it is kept beside the result.
    "$out/$1-check" 2>"$out/$1-stderr.txt"
    grep -q 'kernelmanagerd: the kernel refused the check-in: not privileged (0xdc008017)' \
        "$out/$1-stderr.txt"
    grep -q 'kernelmanagerd: the kernel refused the check-in: no such host (0x10000003)' \
        "$out/$1-stderr.txt"
}

check clang
if command -v gcc-14 >/dev/null 2>&1; then
    check gcc-14
else
    echo "kernelmanagerd: PARTIAL SKIP gcc-14: not installed"
fi
echo "kernelmanagerd: all checks passed"
