<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# MIG fixtures

`*.defs` are the inputs; `golden/` is the output `forge test mig` holds mig to,
byte for byte, with stderr required to be empty.

## Where the goldens come from

They are the output of a migcom whose scanner flex generated from
`migcom.tproj/lexxer.l`, apart from the version line, recorded when they
landed (`0e5f15493a`). They therefore pin the hand-written
`Manifests/mig/scanner/lexxer.c` against the table `lexxer.l` describes: a
keyword mapped to the wrong token, flag or port disposition changes a stub.
They are a regression pin, not a comparison with Apple's own mig binary; a
differential run against one is a W1 item.

`keywords.defs` uses each scanner keyword where it changes a stub. It leaves
out the KernelUser and KernelServer personalities (`kernel.defs` covers
those), `PointerToIfNot` (migcom crashes on it, BUG-34) and `~`, `<`, `>`
and `+`, which no grammar rule uses.

## Running them

    bash Manifests/mig/tests/run.sh <path to mig>

Every path it takes may be relative; the scripts make them absolute before
they change directory.
