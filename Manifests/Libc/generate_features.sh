#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Writes Libc's libc-features.h for the target the build directory belongs to
# through `forge libc-features`, the port of xcodescripts/generate_features.pl
# (ADR-106). The manifest runs the forge command directly; this script is kept for
# calling it by hand from the target's build directory.
set -eu

src=$1
out=$2
# ninja runs from the target's build directory, named for the target.
target=${PWD##*/}
arch=${target%-graphyx}
if [ "$arch" = "$target" ]; then
	echo "generate_features.sh: cannot tell the target from $PWD" >&2
	exit 1
fi

exec "${FORGE:-forge}" libc-features --arch "$arch" "$src" macosx "$out"
