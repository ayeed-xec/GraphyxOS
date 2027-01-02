<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libmp3

Decodes MP3, and layers 1 and 2 of MPEG sound (ADR-1255): a static library for AudioToolbox, without
memory of its own or calls to the system. The design is [Docs/spec/audio.md](../../Docs/spec/audio.md),
"Files".

The decoder is [minimp3](https://github.com/lieff/minimp3), which its authors gave to the public domain
under CC0-1.0. It lies unchanged in `Libraries/minimp3`. What is here gives it one packet at a time, whose
length `libaudiofile` found and this checks again.

Tests: `Tests/host/mp3` and `Tests/host/mp3_fuzz`.
