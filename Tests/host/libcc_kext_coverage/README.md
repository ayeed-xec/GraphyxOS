<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext_coverage

Line and branch coverage for the kernel crypto library in `Kernel/libcc_kext`.

`run.sh` compiles every library unit once with gcc `--coverage`, links each
host suite's `check.c` against those objects and runs the 20 suites, then runs
`extra.c` for what no suite reaches: AES and DES ECB through the mode
accessors, `chacha_incnonce`, and the DER decoders' and encoders' error
returns on malformed input. gcov then reports over the whole source tree.

```
$ bash Tests/host/libcc_kext_coverage/run.sh
...
libcc_kext_coverage: 1774 branches, 22 uncovered (98%); 3916 lines, 159 unexecuted (95%)
```

Build artifacts (objects, `.gcno`, `.gcda`, `.gcov`, `gcov.txt`) go to a
`mktemp` directory, or `$BUILD_DIR` when set. Nothing is written into the
source tree and nothing is deleted.

## Current numbers

1774 branch outcomes, 22 uncovered (98%); 3916 instrumented lines, 159
unexecuted (95%).

Most of the 22 uncovered branch outcomes are the second operand of
short-circuit guards such as `data == NULL && data_size != 0`, which gcc counts
as separate branches but which cannot be reached once the first operand
decides the condition. They are not untested behaviour.

The 159 unexecuted lines are real gaps, concentrated in error handling:

| file | unexecuted lines |
| --- | --- |
| `src/der/der.c` | 38 |
| `src/rsa/rsa_make_pub.c` | 15 |
| `src/modes/chacha20poly1305.c` | 15 |
| `src/rand/random.c` | 11 |
| `src/modes/gcm.c` | 10 |
| `src/modes/ccm.c` | 9 |

`extra.c` already drives the DER malformed-input paths; the remainder are
NULL-argument guards and allocation-failure paths that a host test can only
reach by misusing the API, plus the RSA public-key parser's rejection returns.

## What it guards

`COVERAGE_MIN` (default 98, percent of branch outcomes) and
`COVERAGE_MIN_LINES` (default 95, percent of lines) are regression floors: if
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
