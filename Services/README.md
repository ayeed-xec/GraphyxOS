<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Services

The daemons the system starts for itself: `launchd` first, then `WindowServer`,
`cfprefsd`, `notifyd` and `configd` (DESIGN.md 3.2).

Nothing here yet. Each one is a component: a manifest, an install path under
`/System/Library/...`, and a test that starts it and talks to it. `launchd` comes
first because every other service here is started by it, and the WindowServer
comes with [../PrivateFrameworks/](../PrivateFrameworks/) and
[../Frameworks/AppKit/](../Frameworks/AppKit/) in the graphics wave.
