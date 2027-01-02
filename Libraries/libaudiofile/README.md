<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libaudiofile

Sound files, read and written in plain C (ADR-1242): a static library for AudioToolbox, without
CoreFoundation, memory of its own or calls to the system. It sees a file as two functions that read
and write at a place. The design is [Docs/spec/audio.md](../../Docs/spec/audio.md), "Files".

- `include/audio_file.h`: what AudioToolbox calls.
- `src/file.c`: what all types share; `src/wave.c` and the others: one type each.
- Tests: `Tests/host/audiofile_*`.
