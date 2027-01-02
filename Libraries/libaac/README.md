<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libaac

Decodes AAC of the "low complexity" kind in plain C (ADR-1256): a static library for AudioToolbox, without
memory of its own or calls to the system. The design is [Docs/spec/audio.md](../../Docs/spec/audio.md),
"Files".

The code is ours and follows ISO 14496-3. The tables of the standard come from two libraries under the
Apache License 2.0 ([LICENSE](LICENSE)), which the head of `src/tables.h` names.

**Patents.** AAC is licensed for a fee by Via LA. The licence of this code gives no patent of others. The
library is one that a build can leave out.

Tests: `Tests/host/aac` and `Tests/host/aac_fuzz`.
