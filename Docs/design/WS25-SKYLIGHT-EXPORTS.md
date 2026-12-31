<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# SkyLight's exported functions and CoreGraphics' re-exports (WS-25)

The compatibility surface: the names real programs import, and where each behaviour comes
from. Design for step 4 of ADR-400. ADR-465 records the shape of the list and its rule.

## The rule (from the design's own section)

SkyLight exports the names programs import. The list is ordered by what real programs import,
not by what is easy to write; a private `SLS` or `CGS` name is added only when a real program
is seen to need it (a census under `Docs/spec/census`) and what it does is known from public
documentation or one of our own black-box probes (`Tests/probes/windowserver`). A name alone
is no specification. Every entry in the list carries its source of behaviour: the header, the
spec, the public documentation, or the probe that pinned it.

## The list, in order of import frequency (claim 6's order: window list, displays and modes, events, cursor)

1. **Window list.** `SLSCopyWindowsWithFilter` (workspace and pid filters),
   `SLSCopyManagedWindows`, the window-info record (bounds, level, alpha, on-screen — the same
   fields `WS_MSG_QUERY_WINDOW` returns, ws_wire.h). Source: the header and
   `Docs/spec/windowserver.md`; the record's exact field order comes from the probe of the
   query reply.
2. **Displays and modes.** `SLSCopyManagedDisplays`, `SLSCopyManagedDisplaySpaces`,
   the mode list (width, height, refresh, scale — ws_display.h's `ws_display_mode`).
   Source: the header and WS-22's design; the boot display's mode comes from boot_args.Video.
3. **Events.** `SLSEventCreate`, the post-and-receive pair around the router's inputs
   (ws_router.h). Source: the header, `Docs/spec/windowserver.md`'s input sections, and the
   key-release probe (which app sees a release when the active app changes mid-press).
4. **Cursor.** `SLSCopyCursorLocation` (the pointer's picture and hotspot are the server's,
   from the cursor probe), `SLSSetCursor` for a program's own window.
5. **CoreGraphics re-exports.** The `CGWindowList*` family maps onto 1; `CGDisplay*` onto 2;
   `CGEvent*` creation onto 3. Their re-export is a thin call, and the behaviour each keeps is
   the one the SkyLight name has — a program that switches between the two spellings must not
   see two behaviours.

## What a function must say to be added

- The exact signature (the header's types, not a guess).
- The behaviour and its failure cases: what comes back for a window that is gone, a display
  that is asleep, a filter that matches nothing — each one mapped to a WS_ERR_* or an empty
  result, never a crash.
- The budget it must hold: a window list of 4096 windows (the design's cap) is one bounded
  answer; an event call never blocks longer than the connection's receive timeout.
- Where its behaviour was learned, and what was probed versus read.

## The parts that are deliberately out

- Anything that would let a program name another program's private windows beyond what the
  design's Security section allows (the owner is the audit token's, and another program's
  windows are visible only as the window list shows them).
- Mode changes (the design defers them: the protocol has no messages for it yet).
- Any `SLS`/`CGS` name without a census entry and a known behaviour.

## The kernel-free part

The list itself is data and lives in `Docs/spec/windowserver.md`'s claim 6 and the census; the
shim layer that backs the names with the wire protocol is the SkyLight framework work of a
later step (WS-26 needs Foundation on main first). This design fixes the order, the rule, and
the per-name requirements so that writing the shims is transcription, not discovery.

## How it is tested (planned; no shim is written yet)

Every name in the list will get a host test that drives the shim against the joined harness
(the WS-11 joined suite's model; that suite is not on this branch): the window list matches
what was created, the display list matches
the provider's modes, an event posted reaches the receive, the cursor answers the probe's
picture. On the machine, the census runs again after each real program is ported, and the list
grows only through its rule.
