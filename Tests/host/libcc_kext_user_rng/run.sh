#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The random generator libcorecrypto.dylib gives a user process
# (Kernel/libcc_kext/src/rand/user_rng.c), built for this machine with a
# getentropy() and an <os/lock.h> of the test's own. The known answer comes
# from OpenSSL 3, computed here when its headers are present.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_user_rng.XXXXXX")}
mkdir -p "$dir"

if [ "$(uname -s)" != Linux ]; then
	echo "libcc_kext_user_rng: SKIP: replaces getentropy(2) on Linux only"
	exit 0
fi

library="$root/Kernel/libcc_kext"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src/cpu" "$library/src/digest" "$library/src/mac" "$library/src/misc" \
	"$library/src/modes" "$library/src/rand" -name '*.c' | sort)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_units "$library")
while IFS= read -r line; do units+=("$line"); done < <(cc_accel_modes_units "$library")
clang -std=gnu11 -O1 -Wall -Wextra -Werror -Wshadow -DCC_USERSPACE=1 -D_GNU_SOURCE \
	-I"$library/include" -I"$here/include" \
	-o "$dir/check" "${units[@]}" "$here/check.c" -lpthread

# The answer recorded from OpenSSL 3; recomputed wherever it can be.
known=$(grep -v '^#' "$here/known-answer.txt")
if clang -o "$dir/expected" "$here/expected.c" -lcrypto 2>/dev/null; then
	now=$("$dir/expected")
	if [ "$now" != "$known" ]; then
		echo "libcc_kext_user_rng: OpenSSL gives $now, known-answer.txt says $known" >&2
		exit 1
	fi
fi
"$dir/check" "$known"
