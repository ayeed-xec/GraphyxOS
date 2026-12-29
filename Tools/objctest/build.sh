#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds objctest with the clang first on PATH.
#
#   Tools/objctest/build.sh --out <new path>
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
if [[ $# -ne 2 || "$1" != --out || -z "$2" ]]; then
	echo "usage: Tools/objctest/build.sh --out <new path>" >&2
	exit 2
fi
[[ ! -e "$2" ]] || {
	echo "build.sh: $2 exists; every build gets a new path" >&2
	exit 2
}
mkdir -p "$(dirname "$2")"
linker=()
case $(uname -s) in
Linux) linker=(-fuse-ld=lld) ;;
esac
clang -std=gnu17 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion \
	${linker[@]+"${linker[@]}"} -o "$2" "$here/objctest.c"
