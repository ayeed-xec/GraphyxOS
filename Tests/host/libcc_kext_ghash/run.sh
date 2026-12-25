#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# GHASH (Kernel/libcc_kext) against SP 800-38D's bit-at-a-time definition and
# the published GCM test vectors. On a CPU with PCLMULQDQ every case runs
# through the accelerated path while the oracle stays on the definition.
# Host-only: it compiles the library for this machine with the headers the
# kernel will include.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_ghash.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/modes" -name 'ghash.c' -o -name 'aes_core.c' -o -name 'aes_dispatch.c' -o -name 'aes_ni.c' | sort)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
units+=("$library/src/misc/cc_misc.c" "$library/src/cpu/probe.c")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
	-I"$library/include" -I"$library/src/modes" \
	-o "$dir/check" \
	"${units[@]}" "$root/Tests/host/libcc_kext_ghash/check.c"
"$dir/check"
