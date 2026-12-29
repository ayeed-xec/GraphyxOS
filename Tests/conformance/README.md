<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Tests/conformance

One directory per framework: the behaviours that must hold on macOS and on
GRAPHYX alike, so a claim about parity is a test rather than a reading of a
header (DESIGN.md 3.2, 6).

- [objc4](objc4/): Apple's own tests of the Objective-C runtime. They are in
  `Libraries/objc4/test`; here are the list of those that cannot pass yet and the headers
  they use that the SDK lacks. `Tools/objctest` compiles them, `Tests/images/objc-suite`
  runs them, and `Tests/boot/smoke-objc.sh` boots it (ADR-271).

The next suites arrive with the frameworks that resolve their behaviour. A conformance test may
only assert what both systems do, so it is written against Apple's macOS 26 behaviour and then
run here.

The other tests are how the tree proves itself rather than parity:
[../gates/](../gates/) for the gates, [../host/](../host/) for host-side code,
[../forge/](../forge/) for the orchestrator, [../apps/](../apps/) for the app corpus.
