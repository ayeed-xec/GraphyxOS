<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# PrivateFrameworks

Frameworks with no public header: installed to
`/System/Library/PrivateFrameworks` and linked only by what ships with the OS
(DESIGN.md 3.2).

Nothing here yet. SkyLight, the window server's client library, is the first to
land, and it is the reason this directory exists: a private framework is a
separate component with its own install name, never a corner of AppKit's
directory.
