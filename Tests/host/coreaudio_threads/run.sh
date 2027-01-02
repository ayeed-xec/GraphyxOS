#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# CoreAudio.framework with all its threads, under the thread sanitizer.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
. "$root/Tests/host/coreaudiod_hub/suite.sh"
. "$root/Tests/host/coreaudio/suite.sh"
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/coreaudio_threads.XXXXXX")}
mkdir -p "$dir"
cd "$root"
clang -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -ffp-contract=off \
	-DSUITE='"coreaudio_threads"' "${races[@]}" -ILibraries/libaudiocore/include -ILibraries/libaudiocore/src \
	"${framework_parts[@]}" Tests/host/coreaudio_threads/check.c Libraries/libaudiocore/src/*.c \
	-lm -o "$dir/check"
"$dir/check"
