#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The same as coreaudio_threads, with the service's own control, engines and their threads.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
. "$root/Tests/host/coreaudiod_hub/suite.sh"
. "$root/Tests/host/coreaudio/suite.sh"
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/coreaudiod_threads.XXXXXX")}
mkdir -p "$dir"
cd "$root"
clang -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion -ffp-contract=off \
	-DSUITE='"coreaudiod_threads"' "${races[@]}" -ILibraries/libaudiocore/include -ILibraries/libaudiocore/src \
	"${framework_parts[@]/%Tests\/host\/coreaudio\/world.c/Tests/host/coreaudiod_threads/service.c}" \
	Services/coreaudiod/src/core/{control,engine,settings}.c Tests/host/coreaudio_threads/check.c Libraries/libaudiocore/src/*.c \
	-lm -o "$dir/check"
"$dir/check"
