#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Say whether the clang on PATH has the libFuzzer runtime, and how many host
# suites name it. The stage-1 LLVM is built without that runtime, so in the
# gates a suite that says "libFuzzer if there, else a fixed loop" runs the
# fixed loop, and a suite that skips its fuzzer part skips it: CI then tests
# something else than a machine whose clang has the runtime. This makes the
# difference seen: one line in the log, and a notice on the run when the
# runtime is absent. It never fails; it judges nothing.
#
#   Tools/ci/fuzzer-runtime.sh
set -euo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
suites=0
for script in "$root"/Tests/host/*/run.sh "$root"/Tests/host/*/fuzz.sh; do
	[ -f "$script" ] || continue
	if grep -q -e '-fsanitize=fuzzer' "$script"; then suites=$((suites + 1)); fi
done

probe=$(mktemp -d "${TMPDIR:-/tmp}/fuzzer-runtime.XXXXXX")
printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n);\nint LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n) { return n == 0 ? 0 : (int)*d * 0; }\n' >"$probe/probe.c"
if clang -fsanitize=fuzzer -o "$probe/probe" "$probe/probe.c" >"$probe/log" 2>&1; then
	echo "libFuzzer runtime: present; $suites host suites name it and run their fuzzer"
else
	echo "libFuzzer runtime: absent in $(command -v clang); $suites host suites name it and run their fixed loop or skip that part"
	echo "::notice::libFuzzer runtime absent in the gates' clang: $suites host suites run a fixed loop or skip their fuzzer part here"
fi
