#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# R283: the reader of the probe sdk/tbd, which runs on a Mac only, on stubs of known content.
# Then the whole probe against an SDK made here, with a stand-in for xcrun.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
probe="$root/Tests/probes/sdk/tbd"
base="${BUILD_DIR:-${TMPDIR:-/tmp}}"
mkdir -p "$base"
out="$(mktemp -d "$base/sdk_tbd.XXXXXX")"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined
    -fno-sanitize-recover=all)

clang "${flags[@]}" -I "$probe" "$here/check.c" -o "$out/check"

# probe.h asks for macOS; the parts of it that this probe uses are the C library's.
clang "${flags[@]}" -D__APPLE__ "$probe/main.c" -o "$out/probe"
mkdir -p "$out/bin" "$out/sdk/usr/lib"
cat >"$out/bin/xcrun" <<'XCRUN'
#!/bin/sh
case "$3" in
--show-sdk-path) echo "$FAKE_SDK" ;;
--show-sdk-version) echo 26.4 ;;
--show-sdk-build-version) echo 25X1 ;;
*) exit 1 ;;
esac
XCRUN
chmod +x "$out/bin/xcrun"
cp "$here/umbrella.tbd" "$out/sdk/usr/lib/libSystem.B.tbd"
FAKE_SDK="$out/sdk" PATH="$out/bin:$PATH" "$out/probe" >"$out/probe.txt"
"$out/check" "$here/umbrella.tbd" "$out/probe.txt"
