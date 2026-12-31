#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Links interface.c and the published library to objects of Kernel/libcc_kext
# that were compiled elsewhere, for the coverage gate:
#
#   interface.sh <new folder> <program> <compiler and flags> -- <objects>
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
mkdir -p "$1"
dir=$(cd "$1" && pwd)
program=$2
shift 2
compiler=()
while [ "$1" != -- ]; do
	compiler+=("$1")
	shift
done
shift
export host_cc=${compiler[0]}
# shellcheck source=Tests/host/libcommonCrypto/library.sh
. "$root/Tests/host/libcommonCrypto/library.sh"

theirs_for "${compiler[@]}"
objects "$dir/theirs" "${theirs[@]}"
"${compiler[@]}" "${interface_flags[@]}" -o "$program" "$suite/interface.c" \
	"$suite/entropy.c" "$@" "$dir"/theirs/*.o "${interface_link[@]}"
