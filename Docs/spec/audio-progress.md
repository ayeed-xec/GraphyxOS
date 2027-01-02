<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Sound: progress

The state of the work that [audio.md](audio.md) describes, kept so that it can be continued after a
break. It is updated in the same commit as the work.

## Finished

- **Phase 0, design**: `audio.md`, ADR-1230 to ADR-1253.
- **Phase 1, step 1**: formats and the conversion of samples, with SSE2, AVX2 and NEON forms;
  `Tests/host/audiocore_convert`, `audiocore_bench`. 24-bit samples stay scalar with SSE2 alone, for
  want of a byte shuffle. Putting channels beside each other and apart is left to the compiler's own
  vectors: loops written by hand were not faster.
- **Phase 1, step 2**: mixing, volume, tails and dither; `Tests/host/audiocore_mix`. No loops by hand:
  the compiler's vectors add 7,000 million samples a second.
- **Phase 1, step 3**: channel layouts and matrices; `Tests/host/audiocore_layout`. Tags 100 to 146 have
  the numbers of Apple's published Core Audio Format Specification. Later ones have published names and
  orders but no published numbers, so they are refused until R540 has printed them.

## Next

- **Phase 1**, each a pull request on the one before:
  4. rates, with the measurements of quality and speed.
- **Phase 2**: files.

## Rules to remember

- Branches `wp/audio-<step>`, pushed once. A step that needs one that is not merged yet starts from its
  branch, and its pull request names it as base.
- Before a push: `Tools/ci/check-format.sh`, `check-spdx.sh`, `check-layout.sh`,
  `check-commit-subjects.sh origin/main..HEAD` and `Tests/gates/planted.sh`.
- Readers of files, messages and card data: 24 process-hours of fuzzing before the merge.
- MP3, AAC and Apple Lossless: only after the owner has answered the report (ADR-1243).

## Not verified

- Every claim of `audio.md` about run time, delay and cost of the service and the driver: neither is built.
- How loud macOS plays one channel on two loudspeakers, and two on one: we use 1 and 0.707 (R548).
- The numbers of the tags 147 (in order) and 0xffff (unknown), and of label 45: not in a published
  document that was found (R540).
- Every claim about macOS marked `pending-probe`. No probe of R540 to R555 is written or has run.
- Intel's specification was read only in parts so far; the driver's section is checked against it in
  phase 6.
- Real sound hardware: none is available to this work.
- libaudiocore on arm64 ran under qemu only, not on a processor.
