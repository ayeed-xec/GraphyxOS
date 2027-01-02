# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash
#
# Sets what the suites of CoreAudio.framework on Linux need, for the scripts that source this file
# after the one of coreaudiod_hub: $framework_parts are the flags and sources for
# audiocore_suite. They have blocks, so arm64 is built by clang as well. $root is the top of the tree.
framework_parts=(-std=gnu2x -fblocks "${sound_flags[@]}" -I"$root/Frameworks/CoreAudio/src"
	-pthread -Wno-nullability-completeness -Wno-nonnull
	Frameworks/CoreAudio/src/{client,deprecated,io,listeners,properties}.c
	Services/coreaudiod/src/core/hub.c Services/coreaudiod/src/core/mixer.c
	Tests/host/coreaudio/stand-in.c Tests/host/coreaudio/world.c)
if [ -z "${CC_AARCH64:-}" ]; then
	BUILD_DIR=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/coreaudio.XXXXXX")}
	mkdir -p "$BUILD_DIR"
	CC_AARCH64=$BUILD_DIR/clang-arm64
	printf '#!/bin/sh\nexec clang --target=aarch64-linux-gnu "$@"\n' >"$CC_AARCH64"
	chmod +x "$CC_AARCH64"
fi
