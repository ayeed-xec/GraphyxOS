<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libaudiocore

The arithmetic of sound that CoreAudio, AudioToolbox and `coreaudiod` share (ADR-1232): a static
library in plain C, without Mach, CoreFoundation, memory of its own or locks. The design is
[Docs/spec/audio.md](../../Docs/spec/audio.md).

- `include/`: what the frameworks and the service call.
- `src/kernels_scalar.h` defines each loop; `src/kernels_vector.h` is its vector form, written once,
  and `kernels_sse2.c`, `kernels_avx2.c` and `kernels_neon.c` give it their registers.
- Tests: `Tests/host/audiocore_*`.
