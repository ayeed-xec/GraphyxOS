<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Contributing

## Where code may come from

This matters more than anything else here, because one bad file can put the whole
project at risk.

- **Allowed:** code you wrote, public standards and documentation, and open-source code
  under a licence [DECISIONS.md](DECISIONS.md) accepts (ADR-48).
- **Never:** leaked or confidential Apple material, code from decompiling or
  disassembling Apple binaries, or anything marked for Apple internal use. Apple's
  corecrypto is published under an Internal Use License that forbids redistribution, so
  it falls in this group even though it can be downloaded.
- If you have worked with Apple's private source for a component, do not write that
  component here. Tests, documentation and unrelated parts are still open to you.
- Something Apple does not publish is specified first in `Docs/spec/`, from public
  sources, and then implemented from that specification.
- Results must match macOS 26.5: same names, signatures, return values and output. Test
  against published vectors or documented behaviour, never against your own output.

## Naming

Identifiers describe what a thing is and carry no project prefix: `Image4`, not
`GraphyxImage4`. Names that macOS defines are used exactly as macOS defines them.
Reverse-DNS identifiers use `org.graphyx`. A name or version that other software looks
up has the value macOS has (`com.apple....` for a kext that stands in for one of macOS);
what says who made a thing says GRAPHYX (ADR-840, `Tools/ci/check-kext-ids.sh`).

## Making a change

1. Read [DESIGN.md](DESIGN.md) for where the code belongs.
2. Leave vendored trees untouched. A change to one is a patch in
   `Manifests/<component>/patches`, with its reason in the header.
3. Bring a test that fails without your change.
4. Update [STATUS.md](STATUS.md) if what works has changed.
5. Run the checks before you push:
   `Tools/ci/check-format.sh`, `Tools/ci/check-spdx.sh`, `Tools/ci/check-layout.sh`.
6. Write the commit subject as `scope: what changed`, in lowercase and at most 72
   characters.

New files start with an SPDX line and `Copyright (c) 2026 The GRAPHYX Authors`.
Notices already in a third-party file stay as they are.

## Reporting problems

Open an issue with the commit, the command you ran and its output. Report a security
problem privately through the repository's Security tab, not in an issue.

Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).
