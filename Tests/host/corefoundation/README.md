<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Core Foundation stand-in for host tests (ADR-893)

- Include path: `-I Tests/host/corefoundation/include`. `<CoreFoundation/...>` then gives the tree's own headers.
- Sources: add `Tests/host/corefoundation/src/*.c` to the suite's own.
- Flags: `-std=c11 -pthread -lm`, with clang or gcc; no blocks, ICU, libdispatch or Objective-C.
- Sanitizers: address, undefined and thread all work; give the stand-in the same ones as the suite.
- Leaks: `#include "cf_standin.h"`; `cf_live_objects_total()` must be 0 at the end, `cf_print_live_objects(stdout)` says which types are left.
- Wrong use (a release too many, a freed object, NULL, a wrong type, an index outside) aborts with a message.
- A function it does not have is a link error; an option or encoding it does not have aborts.
- What differs from the real runtime is in the first comment of each file in `src`. Its own suite is `Tests/host/corefoundation_standin`.
