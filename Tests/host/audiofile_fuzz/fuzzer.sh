# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash
#
# The flags that make a fuzzer, in $fuzzer, for the scripts that source this file. $root is the
# top of the tree. A clang without libFuzzer's runtime, as the one of CI, gets alone.c in its
# place: the same target under the same sanitizers and for the same time, with changes that are
# not guided by what the code does. FUZZ_ALONE=1 asks for that one.
# shellcheck disable=SC2034,SC2054,SC2154
fuzzer=(-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)
fuzzer_target='int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);
int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n) { return n == 0 ? 0 : *d & 0; }'
if [ "${FUZZ_ALONE:-0}" = 1 ] ||
	! clang -x c "${fuzzer[@]}" -o "$dir/probe" - <<<"$fuzzer_target" >/dev/null 2>&1; then
	echo "no libFuzzer: changes at random"
	fuzzer=(-fsanitize=address,undefined -fno-sanitize-recover=all
		-DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION "$root/Tests/host/audiofile_fuzz/alone.c")
fi
