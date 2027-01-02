#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Host test of amfi_check_dyld_policy_self: unrestricted and restricted
# (setuid/setgid, __RESTRICT input flag, CS_RESTRICT) processes, and a failing
# csops query failing closed.
set -euo pipefail
cd "$(dirname "$0")"
# A new folder for each run, under the build's own when it names one; nothing
# is removed afterwards.
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libamfi.XXXXXX")}
mkdir -p "$dir"
work=$(mktemp -d "$dir/run.XXXXXX")
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
    -I include -I ../../../Libraries/libamfi/include \
    -Dissetugid=test_issetugid -Dcsops=test_csops \
    -include stub_decl.h \
    ../../../Libraries/libamfi/amfi.c test_amfi.c -o "$work/test_amfi"
"$work/test_amfi"
