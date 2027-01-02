<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libalac

Decodes Apple Lossless in plain C (ADR-1254): a static library for AudioToolbox, without memory of its
own or calls to the system. The design is [Docs/spec/audio.md](../../Docs/spec/audio.md), "Files".

`src/alac.c` is derived from the decoder that Apple published under the Apache License 2.0
([LICENSE](LICENSE), <https://github.com/macosforge/alac>, commit `c38887c5`) and keeps that licence,
with the patent licence in its section 3. It is written anew: one file, integers in place of packed
bytes, and every length that a packet claims is checked.

Tests: `Tests/host/alac` and `Tests/host/alac_fuzz`.
