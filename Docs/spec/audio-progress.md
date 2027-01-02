<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Sound: progress

The state of the work that [audio.md](audio.md) describes, kept so that it can be continued after a
break. It is updated in the same commit as the work.

## Finished

- **Phase 0, design**: `audio.md`, ADR-1230 to ADR-1253.

## Next

- **Phase 1, sound core**: `Libraries/libaudiocore` in steps, each a pull request:
  1. formats, conversion of samples, and their vector code;
  2. mixing, volume and dither;
  3. channel layouts and matrices;
  4. rates, with the measurements of quality and speed.

## Rules to remember

- Branches `wp/audio-<step>`, pushed once. A step that needs one that is not merged yet starts from its
  branch, and its pull request names it as base.
- Before a push: `Tools/ci/check-format.sh`, `check-spdx.sh`, `check-layout.sh`,
  `check-commit-subjects.sh origin/main..HEAD` and `Tests/gates/planted.sh`.
- Readers of files, messages and card data: 24 process-hours of fuzzing before the merge.
- MP3, AAC and Apple Lossless: only after the owner has answered the report (ADR-1243).

## Not verified

- Every claim of `audio.md` about run time, delay and cost: nothing is built.
- Every claim about macOS marked `pending-probe`. No probe of R540 to R555 is written or has run.
- Intel's specification was read only in parts so far; the driver's section is checked against it in
  phase 6.
- Real sound hardware: none is available to this work.
