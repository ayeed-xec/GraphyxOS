<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext_coverage

Line and branch coverage for the kernel crypto library in `Kernel/libcc_kext`.

`run.sh` compiles every library unit once with gcc `--coverage`, or with clang
where there is no gcc, links the checks of nearly every host suite against those
objects and runs them side by side; `run.sh` says which ones stay out and why.
Then come the published CommonCrypto with `Tests/host/libcommonCrypto/interface.c`,
whose wrong keys, short room and failing `malloc` are what the error paths of the
public-key code are for, `extra.c` for what no suite reaches, and `fips_fault.c`
for the failures of the self-tests.

```
$ bash Tests/host/libcc_kext_coverage/run.sh
...
libcc_kext_coverage: 7673 branches after named exclusions; reached 7529 (98%, floor 98%); taken 6421 (83%, ratchet 83% — may only be raised, ADR-68)
libcc_kext_coverage: 64417 lines after named exclusions, 684 unexecuted (98%; raw 97% of 65481)
libcc_kext_coverage: every floor held
```

Build artifacts (objects, `.gcno`, `.gcda`, `.gcov`, `gcov.txt`) go to a
`mktemp` directory, or `$BUILD_DIR` when set. Nothing is written into the
source tree and nothing is deleted.

## What it guards

`COVERAGE_MIN` (default 98, percent of branches reached), `COVERAGE_MIN_TAKEN`
(default 83, percent taken both ways) and `COVERAGE_MIN_LINES` (default 95, percent
of lines) are regression floors: if
a change stops exercising code the run fails and prints the real numbers. They
are not targets to game, and coverage is not a correctness proof - the
suites' vector checks are what prove the arithmetic. `extra.c` checks every
call against a known vector or a documented rejection, so raising coverage
cannot paper over a broken implementation.

## Where it runs

This is a developer-host check, not a `forge test` spec. It needs gcc, and the
gate image is gcc-free by policy (stage-1 clang ships no compiler-rt), so
`Tools/ci/check-host-tools.sh` names this script as an exemption. Run it
before merging a change to `Kernel/libcc_kext` and compare the final numbers
with the ones above.
