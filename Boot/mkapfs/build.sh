#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds mkapfs with the clang first on PATH.
#
#   Boot/mkapfs/build.sh --out <new path>
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
core=$here/../../Kernel/libapfs
if [[ $# -ne 2 || "$1" != --out || -z "$2" ]]; then
	echo "usage: Boot/mkapfs/build.sh --out <new path>" >&2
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
	${linker[@]+"${linker[@]}"} -I"$core/include" -o "$2" \
	"$here"/*.c "$core/src/fletcher.c" "$core/src/hash.c" "$core/src/unicode_tables.c"
